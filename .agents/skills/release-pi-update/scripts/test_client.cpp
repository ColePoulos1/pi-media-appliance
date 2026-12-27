// SPDX-License-Identifier: GPL-2.0-or-later
// Compiled separately by test_release.py against disposable directories and a local CA.
#define APPLIANCE_UPDATE_FIXTURE
#include "application/ApplianceUpdate.cpp"

#include <cassert>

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
  manifest = Request(device, "latest");
  Save(CACHE / "manifest", manifest);
  Save(CACHE / "partial", "bad");
  assert(Run(Job::DOWNLOAD, manifest).delay < 24h); // Corrupt prefix must fail SHA-256.
  assert(!fs::exists(CACHE / "partial"));
  Save(CACHE / "partial", "abc");
  assert(!CanInstall());
  assert(Status().find("Last installed unknown") != std::string::npos);
  Check();
  assert(Busy());
  assert(!Process(false, 0, 12));
  worker.wait();
  assert(!Process(false, 0, 12));
  assert(CanInstall() && Busy());
  assert(Status().find("Downloading 0.2.10") != std::string::npos);
  InstallNow();
  assert(Status().find("Will restart when ready") != std::string::npos);
  assert(!CanInstall());
  worker.wait();
  assert(!Process(false, 0, 12));
  worker.wait();
  assert(Process(false, 0, 12)); // Explicit approval bypasses both idle and window.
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
  assert(!Process(false, 0, 12));
  worker.wait();
  assert(!Process(true, 0, 12)); // Playback invalidates immediate approval.
  assert(!CanInstall());
  assert(!Process(false, 1799, 3));
  assert(!Process(false, 3600, 5));
  assert(!worker.valid());
  fs::remove(CONFIG);
  nextInstall = Clock::now();
  assert(!Process(false, 3600, 3));
  worker.wait();
  assert(!Process(false, 3600, 3));
  fs::rename("device.conf", CONFIG);
  Restore();
  nextInstall = Clock::now();
  assert(!Process(false, 3600, 3));
  worker.wait();
  assert(!Process(true, 3600, 3)); // Playback resumed during verification.
  nextInstall = Clock::now();
  assert(!Process(false, 3600, 3));
  worker.wait();
  assert(Process(false, 3600, 3));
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
