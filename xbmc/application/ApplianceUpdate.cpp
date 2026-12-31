// SPDX-License-Identifier: GPL-2.0-or-later
#include "ApplianceUpdate.h"

#if defined(TARGET_LINUX)
#include "video/ApplianceHardware.h"

#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>

#include <curl/curl.h>
#include <openssl/evp.h>
#include <rapidjson/document.h>

namespace KODI::APPLIANCE::UPDATE
{
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
#ifdef APPLIANCE_UPDATE_FIXTURE
const fs::path SYSTEM = "system";
const fs::path STORAGE = "storage";
#else
const fs::path SYSTEM = "/usr/share/kodi/system";
const fs::path STORAGE = "/storage";
#endif
const fs::path CONFIG = STORAGE / ".config/appliance-update.conf";
const fs::path CACHE = STORAGE / ".cache/appliance-update";
const fs::path INSTALL = STORAGE / ".update";
std::atomic_bool playing{false};

void Require(bool ok)
{
  if (!ok)
    throw std::runtime_error("Update check failed");
}

// Dialog messages must not include raw network or filesystem errors.
class UpdateFailure : public std::runtime_error
{
public:
  using std::runtime_error::runtime_error;
};

std::string Read(const fs::path& path)
{
  std::ifstream file(path);
  return {std::istreambuf_iterator<char>(file), {}};
}

void Save(const fs::path& path, const std::string& value)
{
  const auto tmp = path.string() + ".tmp";
  std::ofstream file(tmp);
  file << value;
  file.close();
  Require(file.good());
  fs::rename(tmp, path);
}

std::string Hex(const std::string& value, size_t bytes)
{
  Require(value.size() == bytes * 2 && value.find_first_not_of("0123456789abcdef") == std::string::npos);
  std::string result;
  for (size_t i = 0; i < value.size(); i += 2)
    result += static_cast<char>(std::stoi(value.substr(i, 2), nullptr, 16));
  return result;
}

using Version = std::array<unsigned, 3>;

Version Numeric(const std::string& text)
{
  Version result{};
  const char* cursor = text.data();
  const char* end = cursor + text.size();
  for (size_t index = 0; index < result.size(); ++index)
  {
    if (index)
      Require(cursor != end && *cursor++ == '.');
    const auto [next, error] = std::from_chars(cursor, end, result[index]);
    Require(error == std::errc{} && next - cursor <= 9 && (next - cursor == 1 || *cursor != '0'));
    cursor = next;
  }
  Require(cursor == end && result >= Version{0, 2, 0});
  return result;
}

std::string Identity(const char* name)
{
  auto value = Read(SYSTEM / name);
  if (!value.empty() && value.back() == '\n')
    value.pop_back();
  return value;
}

struct Image
{
  const std::string target = Identity("appliance-target");
  const Hardware hardware = ParseHardware(target);
  const std::string version = Identity("appliance-update-version");
  const Version number = Numeric(version);
  const std::string revision = Identity("appliance-revision");

  Image()
  {
    Require(hardware != Hardware::Unknown);
    Hex(revision, 20);
  }
};

struct Device
{
  Image image;
  std::string url, token, key, channel;
  Device()
  {
    std::istringstream input(Read(CONFIG));
    std::string target, extra;
    Require(bool(input >> url >> token >> key >> channel >> target) && !(input >> extra) &&
            target == image.target);
    Require(url.find("https://") == 0 && (channel == "stable" || channel == "testing"));
    Hex(token, 32);
    key = Hex(key, 32);
  }
};

struct Release
{
  Version number{};
  uint64_t size{};
  std::string revision, hash, version, target;

  Release(const Device& device, const std::string& manifest)
  {
    Require(manifest.size() > 129 && manifest[128] == '\n');
    const auto sig = Hex(manifest.substr(0, 128), 64);
    const auto body = manifest.substr(129);
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
        EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr,
                                    reinterpret_cast<const unsigned char*>(device.key.data()), 32),
        EVP_PKEY_free);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    Require(key && ctx && EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1 &&
            EVP_DigestVerify(ctx.get(), reinterpret_cast<const unsigned char*>(sig.data()), sig.size(),
                             reinterpret_cast<const unsigned char*>(body.data()), body.size()) == 1);
    rapidjson::Document doc;
    Require(body.find('\0') == std::string::npos &&
            !doc.Parse<rapidjson::kParseIterativeFlag>(body.c_str()).HasParseError() &&
            doc.IsObject() && doc.MemberCount() == 8 && doc.HasMember("schema") &&
            doc["schema"].IsInt() && doc["schema"].GetInt() == 2 && doc.HasMember("size") &&
            doc["size"].IsUint64());
    const auto field = [&](const char* name) {
      Require(doc.HasMember(name) && doc[name].IsString());
      return std::string(doc[name].GetString(), doc[name].GetStringLength());
    };
    size = doc["size"].GetUint64();
    target = field("target");
    Require(target == device.image.target && field("board") == HardwareBoard(device.image.hardware) &&
            field("channel") == device.channel && size > 0 && size <= 1024ULL * 1024 * 1024);
    version = field("version");
    number = Numeric(version);
    revision = field("revision");
    Hex(revision, 20);
    hash = Hex(field("sha256"), 32);
    Require((number == device.image.number) == (revision == device.image.revision));
  }

  std::string Label() const { return version + "-" + target; }
  std::string Id() const { return version; }
  std::string Path() const { return "releases/" + version + "/"; }
};

struct Transfer
{
  std::string text;
  std::ofstream file;
  uint64_t remaining{4096};

  static size_t Write(char* data, size_t width, size_t count, void* user)
  {
    auto& self = *static_cast<Transfer*>(user);
    const auto length = width * count;
    if (length > self.remaining || playing)
      return 0;
    self.remaining -= length;
    if (self.file.is_open())
      return self.file.write(data, length) ? length : 0;
    self.text.append(data, length);
    return length;
  }
};

void CheckResponse(CURLcode result, long status, long expected)
{
  if (result == CURLE_OK && status == expected)
    return;
  if (status == 401 || status == 403)
    throw UpdateFailure("Access denied. Check enrollment or the release window.");
  if (status != 0 && status != expected)
    throw UpdateFailure("Unexpected server response (HTTP " + std::to_string(status) + ").");
  switch (result)
  {
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_RESOLVE_PROXY:
      throw UpdateFailure("Could not resolve the update server. Check DNS.");
    case CURLE_COULDNT_CONNECT:
      throw UpdateFailure("Could not connect to the update server.");
    case CURLE_OPERATION_TIMEDOUT:
      throw UpdateFailure("The update request timed out.");
    case CURLE_PEER_FAILED_VERIFICATION:
      throw UpdateFailure("Server certificate check failed. Check the Pi's date and time.");
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_SSL_CACERT_BADFILE:
      throw UpdateFailure("Could not establish a secure connection.");
    default:
      throw UpdateFailure("Could not complete the update request.");
  }
}

std::string Request(const Device& device,
                    const std::string& path,
                    bool receipt = false,
                    const Release* archive = nullptr)
{
  Transfer transfer;
  const auto part = CACHE / "partial";
  curl_off_t offset = 0;
  if (archive)
  {
    offset = fs::exists(part) ? fs::file_size(part) : 0;
    Require(static_cast<uint64_t>(offset) <= archive->size);
    transfer.remaining = archive->size - offset;
    if (!transfer.remaining)
      return {};
    if (fs::space(CACHE).available <= transfer.remaining + archive->size + 128 * 1024 * 1024)
      throw UpdateFailure("Not enough free space to download the update.");
    transfer.file.open(part, std::ios::binary | std::ios::app);
    if (!transfer.file.good())
      throw UpdateFailure("Could not write to update storage.");
  }
  std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(
      curl_slist_append(nullptr, ("Authorization: Bearer " + device.token).c_str()), curl_slist_free_all);
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  Require(curl && headers);
  auto* handle = curl.get();
  curl_easy_setopt(handle, CURLOPT_URL, (device.url + "/v2/" + path).c_str());
  curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get());
#ifdef APPLIANCE_UPDATE_FIXTURE
  curl_easy_setopt(handle, CURLOPT_CAINFO, "cert.pem");
#endif
  curl_easy_setopt(handle, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(handle, CURLOPT_XFERINFOFUNCTION,
                   +[](void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
                     return playing ? 1 : 0;
                   });
  curl_easy_setopt(handle, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 10L);
  curl_easy_setopt(handle, CURLOPT_TIMEOUT, archive ? 7200L : 20L);
  curl_easy_setopt(handle, CURLOPT_LOW_SPEED_LIMIT, 1L);
  curl_easy_setopt(handle, CURLOPT_LOW_SPEED_TIME, 30L);
  curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, Transfer::Write);
  curl_easy_setopt(handle, CURLOPT_WRITEDATA, &transfer);
  if (receipt)
    curl_easy_setopt(handle, CURLOPT_POSTFIELDS, "");
  if (offset)
    curl_easy_setopt(handle, CURLOPT_RESUME_FROM_LARGE, offset);
  const auto result = curl_easy_perform(handle);
  long code = 0;
  curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &code);
  CheckResponse(result, code, receipt ? 204 : offset ? 206 : 200);
  if (archive)
  {
    transfer.file.close();
    Require(transfer.file.good() && !transfer.remaining);
  }
  return transfer.text;
}

bool Verified(const Release& release)
{
  const auto part = CACHE / "partial";
  if (!fs::exists(part) || fs::file_size(part) != release.size)
    return false;
  std::ifstream file(part, std::ios::binary);
  std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
  Require(ctx && EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) == 1);
  std::array<char, 65536> block;
  while (file)
  {
    file.read(block.data(), block.size());
    Require(!playing && EVP_DigestUpdate(ctx.get(), block.data(), file.gcount()) == 1);
  }
  unsigned char hash[32];
  Require(file.eof() && EVP_DigestFinal_ex(ctx.get(), hash, nullptr) == 1);
  if (release.hash == std::string(reinterpret_cast<char*>(hash), sizeof(hash)))
    return true;
  fs::remove(part);
  return false;
}

enum class Job
{
  CHECK,
  DOWNLOAD,
  STAGE
};

struct Result
{
  std::string message;
  std::string manifest;
  std::chrono::seconds delay{24h};
};

bool Running(const Release& release, const Image& image)
{
  return release.number == image.number && release.revision == image.revision;
}

void RememberRunning(const Release& release)
{
  // A running receipt alone can also mean a freshly flashed image. Only a
  // matching install attempt followed by a boot into that build counts.
  if (Read(CACHE / "attempt") == release.Id() && Read(CACHE / "installed-id") != release.Id())
  {
    Save(CACHE / "installed", std::to_string(std::time(nullptr)));
    Save(CACHE / "installed-id", release.Id());
  }
}

Result Run(Job job, const std::string& expected)
{
  const char* reason = "Invalid device enrollment or installed version.";
  try
  {
    Device device;
    reason = "Could not read or write update storage.";
    fs::create_directories(CACHE);
    const auto saved = Read(CACHE / "manifest");
    if (job == Job::CHECK)
      reason = "Could not request the update offer.";
    const auto manifest = job == Job::CHECK ? Request(device, "latest") : saved;
    reason = "The update offer could not be verified for this device.";
    Require(job == Job::CHECK || manifest == expected);
    const Release release(device, manifest);
    if (job == Job::CHECK)
    {
      reason = "Could not save the last check time.";
      Save(CACHE / "checked", std::to_string(std::time(nullptr)));
      if (Running(release, device.image))
      {
        reason = "Could not save the installed version.";
        RememberRunning(release);
        reason = "Could not report the installed version.";
        Request(device, release.Path() + "installed", true);
        return {"Up to date", {}};
      }
    }
    if (release.number <= device.image.number)
      throw UpdateFailure("The server is offering an older update.");
    if (Read(CACHE / "attempt") == release.Id())
      return {"Update failed. Manual recovery required", {}};
    if (job == Job::STAGE)
    {
      reason = "The downloaded update failed verification.";
      Require(Read(CACHE / "verified") == release.Id() && Verified(release));
      if (fs::space(CACHE).available <= release.size + 128 * 1024 * 1024)
        throw UpdateFailure("Not enough free space to prepare the update.");
      return {"Ready to restart", manifest};
    }
    if (job == Job::CHECK)
    {
      if (saved != manifest)
      {
        reason = "The new offer conflicts with the cached update.";
        if (!saved.empty())
          Require(release.number > Release(device, saved).number);
        reason = "Could not save the update offer.";
        fs::remove(CACHE / "verified");
        fs::remove(CACHE / "partial");
        Save(CACHE / "manifest", manifest);
      }
      return {"Downloading " + release.Label(), manifest};
    }
    reason = "Could not download the update.";
    Request(device, release.Path() + "update.tar", false, &release);
    reason = "The downloaded update failed verification.";
    Require(Verified(release));
    reason = "Could not save update verification.";
    Save(CACHE / "verified", release.Id());
    Result ready{"Update " + release.Label() + " is ready", manifest};
    try
    {
      Request(device, release.Path() + "verified", true);
    }
    catch (const std::exception&)
    {
      // The host can go offline after the last byte. Keep the verified offer
      // and any matching Install Now request, and retry reporting later.
      ready.delay = 1h;
    }
    return ready;
  }
  catch (const UpdateFailure& failure)
  {
    return {failure.what() + std::string(" Will retry."), {}, playing ? 5min : 1h};
  }
  catch (const std::filesystem::filesystem_error&)
  {
    return {"Could not access update storage. Will retry.", {}, playing ? 5min : 1h};
  }
  catch (const std::exception&)
  {
    return {std::string(reason) + " Will retry.", {}, playing ? 5min : 1h};
  }
}

std::future<Result> worker;
Clock::time_point nextCheck = Clock::now() + 1min;
Clock::time_point nextInstall{};
std::string message = "Waiting for update check";
Job job = Job::CHECK;
std::string offer;
std::string immediate;
bool checkRequested = false;

class InstallSchedule
{
public:
  bool Due(int date, int minute)
  {
    constexpr int start = 3 * 60;
    constexpr int end = 5 * 60;
    if (minute < start || minute >= end)
      return false;

    if (date != m_date)
    {
      if (Clock::now() < m_retry)
        return false;
      try
      {
        const auto path = CACHE / "install-minute";
        int savedDate, target;
        std::istringstream input(Read(path));
        if (!(input >> savedDate >> target) || savedDate != date || target < start || target >= end)
        {
          std::random_device random;
          target = std::uniform_int_distribution<int>(start, end - 1)(random);
          fs::create_directories(CACHE);
          Save(path, std::to_string(date) + " " + std::to_string(target));
        }
        m_date = date;
        m_target = target;
      }
      catch (const std::exception&)
      {
        // Don't install automatically with an unsaved target or block manual checks.
        m_retry = Clock::now() + 1min;
        return false;
      }
    }
    return minute >= m_target;
  }

private:
  int m_date{-1};
  int m_target{0};
  Clock::time_point m_retry{};
};

InstallSchedule schedule;

// Recover verified downloads and recognize a successful reboot even offline.
void Restore()
{
  offer.clear();
  const auto saved = Read(CACHE / "manifest");
  if (saved.empty())
    return;
  try
  {
    const Device device;
    const Release release(device, saved);
    if (Running(release, device.image))
      RememberRunning(release);
    else if (release.number > device.image.number &&
             Read(CACHE / "attempt") != release.Id() && Read(CACHE / "verified") == release.Id() &&
             fs::is_regular_file(CACHE / "partial") && fs::file_size(CACHE / "partial") == release.size)
    {
      offer = saved;
      message = "Update " + release.Label() + " is ready";
    }
  }
  catch (const std::exception&)
  {
    // Missing provisioning or invalid cache. Leave the next online check scheduled.
  }
}

void Start(Job task)
{
  job = task;
  worker = std::async(std::launch::async, Run, task, offer);
}

std::string LocalTime(const fs::path& path, const char* fallback)
{
  std::time_t when{};
  std::istringstream(Read(path)) >> when;
  char date[32]{};
  std::tm local{};
  if (when && localtime_r(&when, &local))
    std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", &local);
  return date[0] ? date : fallback;
}
} // namespace

bool Enabled()
{
  static const bool enabled = std::ifstream(CONFIG).good() &&
                              std::ifstream(SYSTEM / "appliance-update-version").good();
  return enabled;
}

void Shutdown()
{
  playing = true;
  if (worker.valid())
    worker.wait();
}

bool Busy()
{
  return worker.valid() || checkRequested || !immediate.empty();
}

void Check()
{
  if (!Busy())
  {
    checkRequested = true;
    message = "Check requested";
  }
}

bool CanInstall()
{
  return !playing && !offer.empty() && immediate.empty() && !checkRequested &&
         (!worker.valid() || job == Job::DOWNLOAD);
}

void InstallNow()
{
  if (CanInstall())
    immediate = offer; // Consent applies only to this exact signed manifest.
}

std::string InstalledVersion()
{
  try
  {
    const Image image;
    return image.version + "-" + image.target;
  }
  catch (const std::exception&)
  {
    return {};
  }
}

std::string Status()
{
  const auto version = InstalledVersion();
  return "Version " + version + " · Last check " + LocalTime(CACHE / "checked", "never") +
         "\nLast installed " + LocalTime(CACHE / "installed", "unknown") + "\n" +
         (playing ? "Stop playback to update" : message) +
         (!immediate.empty() && job == Job::DOWNLOAD ? " · Will restart when ready" : "");
}

bool Process(bool active, int idleSeconds, int localDate, int minuteOfDay)
{
  playing = active;
  if (active)
    immediate.clear();
  const auto now = Clock::now();
  try
  {
    if (std::time(nullptr) < 1704067200)
    {
      message = "Waiting for the system clock";
      return false;
    }
    // Sample again on the application tick that consumes the asynchronous STAGE result.
    const bool overnight = schedule.Due(localDate, minuteOfDay) && !active && idleSeconds >= 1800;
    static bool initialized = false;
    if (!initialized)
    {
      Restore();
      initialized = true;
    }
    if (worker.valid())
    {
      if (worker.wait_for(0s) != std::future_status::ready)
        return false;
      auto result = worker.get();
      if (job != Job::STAGE)
        nextCheck = now + result.delay + std::chrono::seconds(std::random_device{}() % 301);
      if (result.manifest.empty())
      {
        immediate.clear();
        Restore();
        message = result.message;
        return false;
      }
      message = result.message;
      offer = result.manifest;
      if (job == Job::CHECK)
      {
        if (active)
        {
          nextCheck = now + 5min;
          Restore();
          return false;
        }
        Start(Job::DOWNLOAD);
        return false;
      }
      if (job == Job::STAGE)
      {
        const bool authorized = overnight || immediate == offer;
        immediate.clear();
        if (!authorized)
        {
          nextInstall = now; // Lost eligibility, not a verification failure.
          message = "Update ready for overnight installation";
          return false;
        }
        fs::create_directories(INSTALL);
        for (const auto& entry : fs::directory_iterator(INSTALL))
        {
          const auto name = entry.path().filename();
          if (name != ".keep" && name != "README" && name != "README.txt")
          {
            message = "Another update is already staged";
            return false;
          }
        }
        Save(CACHE / "attempt", Release(Device{}, offer).Id());
        fs::rename(CACHE / "partial", INSTALL / "appliance.tar");
        offer.clear();
        return true;
      }
    }
    if (active)
      return false;
    if (!offer.empty() && (immediate == offer || (overnight && now >= nextInstall)))
    {
      nextInstall = now + 15min;
      message = "Verifying update before restart";
      Start(Job::STAGE);
    }
    else if (checkRequested || now >= nextCheck)
    {
      checkRequested = false;
      message = "Checking for updates";
      Start(Job::CHECK);
    }
  }
  catch (const std::exception&)
  {
    immediate.clear();
    message = "Unable to stage update";
    nextCheck = now + 1h;
  }
  return false;
}
} // namespace KODI::APPLIANCE::UPDATE
#else
namespace KODI::APPLIANCE::UPDATE
{
bool Enabled() { return false; }
void Shutdown() {}
void Check() {}
bool Busy() { return false; }
bool CanInstall() { return false; }
void InstallNow() {}
std::string InstalledVersion() { return {}; }
std::string Status() { return {}; }
bool Process(bool, int, int, int) { return false; }
} // namespace KODI::APPLIANCE::UPDATE
#endif
