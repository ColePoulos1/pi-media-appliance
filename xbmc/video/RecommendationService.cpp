/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "RecommendationService.h"

#include "AppliancePlayback.h"
#include "ApplianceState.h"
#include "ServiceBroker.h"
#include "filesystem/File.h"
#include "utils/Digest.h"
#include "utils/JSONVariantWriter.h"
#include "utils/JobManager.h"
#include "utils/URIUtils.h"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <limits>
#include <random>
#include <set>

namespace KODI::APPLIANCE
{
namespace
{
constexpr int DAY = 24 * 60 * 60;

int Jitter(int low, int high)
{
  static thread_local std::mt19937 random(std::random_device{}());
  return std::uniform_int_distribution<int>(low, high)(random);
}

std::string PagePath(const std::string& directory, const std::string& key)
{
  using KODI::UTILITY::CDigest;
  return directory + CDigest::Calculate(CDigest::Type::SHA256, key) + ".json";
}

bool Store(const std::string& path, const CVariant& data)
{
  std::string json;
  return CJSONVariantWriter::Write(data, json, true) && WriteState(path, json, true);
}

std::string MediaType(const std::string& key)
{
  return key.substr(0, key.find(':'));
}

bool ExcludeHistory(CVariant& rows, const std::vector<RecommendationSeed>& history)
{
  if (!rows.isArray() || rows.empty())
    return false;

  std::set<std::string> keys;
  std::set<std::string> types;
  for (const auto& seed : history)
  {
    keys.insert(seed.Key());
    if (seed.eligible)
      types.insert(seed.type);
  }
  const auto size = rows.size();
  for (unsigned int i = size; i > 0; --i)
  {
    const auto& row = rows[i - 1];
    const auto type = row["media_type"].asString();
    if (!types.count(type) || keys.count(type + ":tmdb:" + row["id"].asString()))
      rows.erase(i - 1);
  }
  return rows.size() != size;
}
} // namespace

struct RecommendationService::Result
{
  std::string key;
  RecommendationResponse page;
  CVariant ranked;
};

// A low-priority job handles at most one HTTP request. No thread is held
// while waiting for the next slot or yielding to an interactive operation.
struct RecommendationService::Batch
{
  std::atomic_bool cancelled{false};
  std::string root;
  std::vector<RecommendationSeed> history;
  std::vector<RecommendationSeed> selected;
  std::map<std::string, CVariant> pages;
  std::map<std::string, std::string> cached;

  std::shared_ptr<Result> Run(const Fetch& fetch)
  {
    auto result = std::make_shared<Result>();
    for (const auto& [key, path] : cached)
    {
      if (cancelled)
        return result;
      auto rows = ReadJson(path);
      if (rows.isArray())
        pages.emplace(key, std::move(rows));
    }
    cached.clear();
    for (const auto& seed : selected)
    {
      if (cancelled)
        return result;
      const auto key = seed.Key();
      if (pages.count(key))
        continue;
      if (!result->key.empty())
        return result;
      result->key = key;
      result->page = fetch("/" + seed.type + "/" + std::to_string(seed.id) +
                               "/recommendations?page=1",
                           cancelled);
      if (!result->page.rows.isArray())
        return result;
      pages.emplace(key, result->page.rows);
    }
    for (auto& seed : selected)
    {
      if (cancelled)
        return result;
      if (seed.type != "movie" || !seed.genres.empty())
        continue;
      const auto genres = LoadIndexEntry({{}, seed.Key(), {}}, root)["genres"];
      for (auto it = genres.begin_array(); it != genres.end_array(); ++it)
      {
        const int id = (*it)["id"].asInteger32();
        if (id > 0)
          seed.genres.push_back(id);
      }
    }
    const auto cutoff = (CDateTime::GetCurrentDateTime() - CDateTimeSpan(7, 0, 0, 0)).GetAsDBDate();
    // Share the request budget and cache, but score and diversify each row independently.
    result->ranked = CVariant::VariantTypeArray;
    for (const auto* type : {"movie", "tv"})
    {
      const auto matches = [type](const auto& seed) { return seed.type == type; };
      std::vector<RecommendationSeed> titles, seeds;
      std::copy_if(history.begin(), history.end(), std::back_inserter(titles), matches);
      std::copy_if(selected.begin(), selected.end(), std::back_inserter(seeds), matches);
      auto rows = RankRecommendations(titles, seeds, pages, cutoff);
      for (auto it = rows.begin_array(); it != rows.end_array(); ++it)
        result->ranked.push_back(std::move(*it));
    }
    return result;
  }
};

RecommendationService::RecommendationService(Fetch fetch) : m_fetch(std::move(fetch))
{
}

RecommendationService::~RecommendationService()
{
  Cancel();
}

void RecommendationService::Cancel()
{
  // A transfer may already have completed with a Retry-After header. Consume
  // it on the next Home frame unless the profile or history was cleared.
  if (m_batch)
    m_batch->cancelled = true;
  if (!m_pending.valid())
    m_batch.reset();
}

void RecommendationService::Save() const
{
  Store(m_directory + "state.json", m_state);
}

void RecommendationService::SetHistory(const std::string& root,
                                       std::vector<RecommendationSeed> history,
                                       int64_t now,
                                       bool excludeFamily)
{
  const auto directory =
      root.empty() ? std::string{} : URIUtils::AddFileToFolder(root, "recommendations/");
  const bool changed = m_directory != directory;
  if (changed)
  {
    Cancel();
    m_pending = {};
    m_batch.reset();
    m_directory = directory;
    auto saved = directory.empty() ? CVariant{} : ReadJson(directory + "state.json");
    m_state = saved.isObject() ? std::move(saved) : CVariant{};
  }
  m_history = std::move(history);
  if (directory.empty())
    return;
  // Keep all started titles out of results, even those we never send to TMDb.
  constexpr int FAMILY = 10751;
  constexpr int KIDS = 10762;
  std::set<std::string> excluded, types;
  for (auto& seed : m_history)
  {
    seed.eligible = !excludeFamily || std::none_of(seed.genres.begin(), seed.genres.end(),
                                                  [](int id) { return id == FAMILY || id == KIDS; });
    if (seed.eligible)
      types.insert(seed.type);
    else
      excluded.insert(seed.Key());
  }
  if (types.empty())
  {
    m_history.clear();
    Cancel();
    m_pending = {};
    m_batch.reset();
    if (changed || !m_state.isNull())
    {
      std::error_code error;
      std::filesystem::remove_all(std::filesystem::u8path(directory), error);
      m_state = {};
    }
    return;
  }

  // Kodi deserializes JSON null as an immutable CVariant. Persist empty
  // containers and a numeric deadline even during the first incomplete pass.
  if (!m_state.isObject())
  {
    m_state["feed"]["results"] = CVariant::VariantTypeArray;
    m_state["cache"] = CVariant::VariantTypeObject;
    m_state["next"] = 0;
    m_state["failures"] = 0;
    m_state["running"] = false;
  }
  bool dirty = ExcludeHistory(m_state["feed"]["results"], m_history);
  // A first watch of the other kind should not wait for tomorrow's refresh.
  // Compare with the persisted sample so this also works after a restart.
  auto& selected = m_state["selected"];
  std::set<std::string> sampled;
  bool invalid = (m_state.isMember("excludeFamily") && m_state["excludeFamily"].asBoolean()) !=
                 excludeFamily;
  for (auto it = selected.begin_array(); it != selected.end_array(); ++it)
  {
    sampled.insert(MediaType(it->asString()));
    invalid |= excluded.count(it->asString()) != 0;
  }
  if (invalid || (!sampled.empty() && sampled != types))
  {
    Cancel();
    if (invalid)
      m_state["feed"]["results"] = CVariant::VariantTypeArray;
    m_state["excludeFamily"] = excludeFamily;
    selected = CVariant::VariantTypeArray;
    m_state["running"] = false;
    if (!m_state["failures"].asInteger() && m_state["next"].asInteger() > now + 5)
      m_state["next"] = 0;
    dirty = true;
  }
  auto& cache = m_state["cache"];
  for (auto it = cache.begin_map(); it != cache.end_map();)
  {
    const auto key = it++->first;
    if (!types.count(MediaType(key)) || excluded.count(key))
    {
      XFILE::CFile::Delete(PagePath(directory, key));
      cache.erase(key);
      dirty = true;
    }
  }
  const auto next = m_state["next"].asInteger();
  if (changed && next > 0 && next <= now)
  {
    m_state["next"] = now + Jitter(5 * 60, 30 * 60);
    dirty = true;
  }
  if (dirty)
    Save();
}

void RecommendationService::Start(int64_t now)
{
  m_batch = std::make_shared<Batch>();
  m_batch->root = URIUtils::GetParentPath(m_directory);
  m_batch->history = m_history;
  auto& selected = m_state["selected"];
  if (m_state["running"].asBoolean())
  {
    for (auto it = selected.begin_array(); it != selected.end_array(); ++it)
    {
      const auto key = it->asString();
      const auto found = std::find_if(m_history.begin(), m_history.end(),
                                      [&](const auto& seed) { return seed.Key() == key; });
      if (found != m_history.end() && found->eligible)
        m_batch->selected.push_back(*found);
    }
  }
  if (m_batch->selected.empty())
  {
    m_batch->selected = SelectRecommendationSeeds(m_history, std::random_device{}());
    selected = CVariant::VariantTypeArray;
    for (const auto& seed : m_batch->selected)
      selected.push_back(seed.Key());
    m_state["running"] = true;
  }

  auto& cache = m_state["cache"];
  for (auto it = cache.begin_map(); it != cache.end_map();)
  {
    if (it->second.asInteger() <= now)
    {
      const auto key = it++->first;
      XFILE::CFile::Delete(PagePath(m_directory, key));
      cache.erase(key);
    }
    else
      ++it;
  }
  for (const auto& seed : m_batch->selected)
  {
    const auto key = seed.Key();
    if (cache.isMember(key))
      m_batch->cached.emplace(key, PagePath(m_directory, key));
  }
  Save();
}

bool RecommendationService::Finish(Result& result, int64_t now)
{
  if (!result.key.empty() && !result.page.rows.isArray())
  {
    // Preserve the last complete row on transport errors and malformed replies.
    const int failures = std::clamp(m_state["failures"].asInteger32(), 0, 8);
    const int base = 15 << failures;
    const auto wait = std::max<int64_t>(result.page.retryAfter, Jitter(base, 2 * base));
    m_state["failures"] = failures + 1;
    m_state["next"] = now + std::min(wait, std::numeric_limits<int64_t>::max() - now);
    m_batch.reset();
    Save();
    return false;
  }
  if (!result.key.empty() && Store(PagePath(m_directory, result.key), result.page.rows))
    m_state["cache"][result.key] = now + 7 * DAY;

  m_state["failures"] = 0;
  const bool complete = result.ranked.isArray();
  if (complete)
  {
    ExcludeHistory(result.ranked, m_history);
    m_state["feed"]["results"] = std::move(result.ranked);
    m_state["running"] = false;
    m_state["next"] = now + Jitter(DAY, 30 * 3600);
    m_batch.reset();
  }
  else
    m_state["next"] = now + Jitter(2, 5);
  Save();
  return complete;
}

bool RecommendationService::Poll(bool allowNetwork, int64_t now)
{
  if (m_pending.valid())
  {
    if (m_pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return false;
    std::shared_ptr<Result> result;
    try
    {
      result = m_pending.get();
    }
    catch (const std::future_error&)
    {
      // Kodi may have dropped a queued job during shutdown.
      m_batch.reset();
      return false;
    }
    if (m_batch->cancelled)
    {
      m_batch.reset();
      if (result->key.empty())
        return false;
      // Discard a late page from an invalidated sample, but honor Retry-After.
      if (result->page.retryAfter == 0 &&
          (!m_state["running"].asBoolean() || !result->page.rows.isArray()))
      {
        m_state["next"] = now + Jitter(2, 5);
        Save();
        return false;
      }
    }
    return Finish(*result, now);
  }

  if (!allowNetwork || m_directory.empty() || m_history.empty() || now < m_state["next"].asInteger())
    return false;

  if (!m_batch)
    Start(now);
  auto job = std::make_shared<std::packaged_task<std::shared_ptr<Result>()>>(
      [batch = m_batch, fetch = m_fetch] { return batch->Run(fetch); });
  m_pending = job->get_future();
  CServiceBroker::GetJobManager()->Submit([job] { (*job)(); }, CJob::PRIORITY_LOW);
  return false;
}
} // namespace KODI::APPLIANCE
