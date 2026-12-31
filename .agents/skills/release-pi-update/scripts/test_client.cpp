// SPDX-License-Identifier: GPL-2.0-or-later
// Compiled separately by test_release.py against disposable directories and a local CA.
#define APPLIANCE_UPDATE_FIXTURE
#include "application/ApplianceUpdate.cpp"

#include <cassert>
#include <set>

int main()
{
  using namespace KODI::APPLIANCE::UPDATE;
  using namespace std::chrono_literals;
  assert(Enabled());
  const Device device;
  assert(InstalledVersion() == "0.2.9-" + device.image.target);
  for (const auto& entry : fs::directory_iterator("invalid"))
  {
    try
    {
      Release invalid(device, Read(entry.path()));
      assert(false);
    }
    catch (const std::runtime_error&)
    {
    }
  }
  auto manifest = Request(device, "latest");
  Release release(device, manifest);
  assert(release.version == "0.2.10");
  manifest.back() ^= 1;
  try
  {
    Release invalid(device, manifest);
    assert(false);
  }
  catch (const std::runtime_error&)
  {
  }
  fs::create_directories(CACHE);
  constexpr int today = 20261231;
  constexpr int tomorrow = 20270101;
  const auto scheduleFile = CACHE / "install-minute";
  std::set<int> minutes;
  for (int i = 0; i < 100; ++i)
  {
    fs::remove(scheduleFile);
    InstallSchedule pi;
    assert(!pi.Due(today, 179));
    assert(!fs::exists(scheduleFile));
    int target = 180;
    while (target < 300 && !pi.Due(today, target))
      ++target;
    assert(target < 300);
    minutes.insert(target);
    InstallSchedule reboot;
    assert(!reboot.Due(today, target - 1));
    assert(reboot.Due(today, target));
    assert(!reboot.Due(today, 300));
    assert(reboot.Due(tomorrow, 299));
    assert(Read(scheduleFile).find("20270101 ") == 0);
  }
  assert(minutes.size() > 40);

  Save(scheduleFile, "20261231 257");
  manifest = Request(device, "latest");
  Save(CACHE / "manifest", manifest);
  Save(CACHE / "partial", "bad");
  const auto corrupt = Run(Job::DOWNLOAD, manifest);
  assert(corrupt.delay < 24h); // Corrupt prefix must fail SHA-256.
  assert(corrupt.message == "The downloaded update failed verification. Will retry.");
  assert(!fs::exists(CACHE / "partial"));
  Save(CACHE / "partial", "abc");
  assert(!CanInstall());
  assert(Status().find("Last installed unknown") != std::string::npos);
  Check();
  assert(Busy());
  assert(!Process(false, 0, today, 720));
  worker.wait();
  assert(!Process(false, 0, today, 720));
  assert(CanInstall() && Busy());
  assert(Status().find("Downloading 0.2.10") != std::string::npos);
  InstallNow();
  assert(Status().find("Will restart when ready") != std::string::npos);
  assert(!CanInstall());
  worker.wait();
  assert(!Process(false, 0, today, 720));
  worker.wait();
  assert(Process(false, 0, today, 720)); // Explicit approval bypasses both idle and window.
  assert(!CanInstall());
  assert(Read(INSTALL / "appliance.tar") == "abcdef");
  assert(Run(Job::CHECK, {}).message.find("failed") != std::string::npos);
  assert(!fs::exists(CACHE / "installed"));

  // Restore the same verified payload to exercise the scheduled path independently.
  fs::rename(INSTALL / "appliance.tar", CACHE / "partial");
  fs::remove(CACHE / "attempt");
  assert(Run(Job::DOWNLOAD, manifest).delay == 24h); // Repeated receipt from one device.
  assert(Verified(release));
  const auto config = Read(CONFIG);
  auto revoked = config;
  revoked.replace(config.find(device.token), device.token.size(), device.token.size(), '0');
  Save(CONFIG, revoked);
  const auto offline = Run(Job::DOWNLOAD, manifest);
  assert(offline.manifest == manifest && offline.delay == 1h); // Rejected receipt.
  Check();
  assert(!Process(false, 0, today, 720));
  worker.wait();
  assert(!Process(false, 0, today, 720));
  assert(CanInstall()); // Keep the verified cached offer after the check fails.
  assert(Status().find("Access denied. Check enrollment or the release window.") != std::string::npos);
  Save(CONFIG, config);
  Restore();
  assert(CanInstall());
  assert(Run(Job::STAGE, "different manifest").manifest.empty());
  for (const std::string target : {"", "pi4", device.image.target == "pi3" ? "pi5" : "pi3"})
  {
    Save(SYSTEM / "appliance-target", target);
    assert(Run(Job::STAGE, manifest).manifest.empty());
    Restore();
    assert(!CanInstall());
  }
  Save(SYSTEM / "appliance-target", device.image.target);
  Restore();
  Save(CACHE / "partial", "abcdeg");
  assert(Run(Job::STAGE, manifest).manifest.empty()); // Recheck hash even after verification.
  Save(CACHE / "partial", "abcdef");
  InstallNow();
  assert(!Process(false, 0, today, 720));
  worker.wait();
  assert(!Process(true, 0, today, 720)); // Playback invalidates immediate approval.
  assert(!CanInstall());
  assert(!Process(false, 3600, today, 179));
  assert(!Process(false, 3600, today, 256));
  assert(!Process(false, 1799, today, 257));
  assert(!Process(true, 3600, today, 257));
  assert(!worker.valid());
  fs::remove(CONFIG);
  nextInstall = Clock::now();
  assert(!Process(false, 3600, today, 257));
  worker.wait();
  assert(!Process(false, 3600, today, 257));
  fs::rename("device.conf", CONFIG);
  Restore();
  nextInstall = Clock::now();
  assert(!Process(false, 3600, today, 257));
  worker.wait();
  assert(!Process(true, 3600, today, 257)); // Playback resumed during verification.
  assert(!Process(false, 1800, today, 258));
  worker.wait();
  assert(!Process(false, 0, today, 258)); // Remote input interrupted staging.
  assert(!Process(false, 1800, today, 299));
  worker.wait();
  assert(!Process(false, 1800, today, 300)); // Verification ran past the deadline.
  assert(!fs::exists(CACHE / "attempt") && !fs::exists(INSTALL / "appliance.tar"));
  assert(!Process(false, 3600, today, 301));
  assert(!worker.valid());
  assert(!Process(false, 3600, tomorrow, 299));
  worker.wait();
  assert(Process(false, 3600, tomorrow, 299));
  assert(Read(INSTALL / "appliance.tar") == "abcdef");
  Save(SYSTEM / "appliance-update-version", release.Id());
  Restore();
  assert(!fs::exists(CACHE / "installed")); // Revision has not matched yet.
  Save(SYSTEM / "appliance-revision", release.revision + "\n");
  fs::remove(CACHE / "attempt");
  Restore();
  assert(!fs::exists(CACHE / "installed")); // A fresh flash is not an OTA attempt.
  Save(CACHE / "attempt", release.Id());
  Restore(); // Offline first boot records the date before the first online check.
  assert(!CanInstall());
  assert(Status().find("Version 0.2.10") != std::string::npos);
  assert(Status().find("Last installed unknown") == std::string::npos);
  Save(CACHE / "installed", "1704067201");
  assert(Run(Job::CHECK, {}).message == "Up to date");
  assert(Read(CACHE / "installed") == "1704067201");
  Save(SYSTEM / "appliance-update-version", "0.2.11");
  Save(SYSTEM / "appliance-revision", std::string(40, 'd'));
  assert(Run(Job::CHECK, {}).delay < 24h);
}
