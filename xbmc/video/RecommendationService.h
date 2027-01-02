/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "RecommendationRanking.h"

#include <atomic>
#include <ctime>
#include <functional>
#include <future>
#include <memory>

namespace KODI::APPLIANCE
{
struct RecommendationResponse
{
  CVariant rows;
  int64_t retryAfter{0};
};

RecommendationResponse QueryRecommendations(const std::string& route,
                                             const std::atomic_bool& cancelled);

// Home owns this service. Only the GUI thread commits results, so a cancelled
// worker cannot resurrect a reset history or write to another profile.
class RecommendationService
{
public:
  using Fetch = std::function<RecommendationResponse(const std::string&, const std::atomic_bool&)>;
  explicit RecommendationService(Fetch fetch = QueryRecommendations);
  ~RecommendationService();

  void SetHistory(const std::string& root,
                  std::vector<RecommendationSeed> history,
                  int64_t now = std::time(nullptr),
                  bool excludeFamily = false);
  const CVariant& Feed() const { return m_state["feed"]; }
  bool Poll(bool allowNetwork, int64_t now = std::time(nullptr));
  void Cancel();

private:
  struct Batch;
  struct Result;
  void Save() const;
  void Start(int64_t now);
  bool Finish(Result& result, int64_t now);

  Fetch m_fetch;
  std::string m_directory;
  CVariant m_state;
  std::vector<RecommendationSeed> m_history;
  std::shared_ptr<Batch> m_batch;
  std::future<std::shared_ptr<Result>> m_pending;
};
} // namespace KODI::APPLIANCE
