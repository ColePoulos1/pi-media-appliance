// SPDX-License-Identifier: GPL-2.0-or-later
// Compiled separately by test_release.py against disposable directories and a local CA.
#define APPLIANCE_UPDATE_FIXTURE
#include "application/ApplianceUpdate.cpp"

#include <cassert>
#include <thread>

int main()
{
  using namespace KODI::APPLIANCE::UPDATE;
  using namespace std::chrono_literals;
  assert(Enabled());
  const Device device;
  auto manifest = Request(device, "latest");
  Release release(device, manifest);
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
  Save(CACHE / "manifest", Request(device, "latest"));
  Save(CACHE / "partial", "bad");
  assert(Run(false).delay < 24h); // Appending to a corrupt prefix must fail SHA-256.
  assert(!fs::exists(CACHE / "partial"));
  Save(CACHE / "partial", "abc");
  assert(Run(false).delay == 24h);
  assert(Verified(release));
  assert(Run(false).delay == 24h); // Repeated receipt from the same device.
  assert(!Process(true, 3600, 3));
  assert(!Process(false, 1799, 3));
  assert(!Process(false, 3600, 5));
  assert(!worker.valid());
  fs::remove(CONFIG);
  assert(!Process(false, 3600, 3));
  worker.wait();
  assert(!Process(false, 3600, 3));
  fs::rename("device.conf", CONFIG);
  nextInstall = Clock::now();
  assert(!Process(false, 3600, 3));
  worker.wait();
  assert(!Process(true, 3600, 3)); // Playback resumed during verification.
  nextInstall = Clock::now();
  assert(!Process(false, 3600, 3));
  worker.wait();
  assert(Process(false, 3600, 3));
  assert(Read(INSTALL / "appliance.tar") == "abcdef");
  assert(Run(false).message.find("failed") != std::string::npos);
  Save(SYSTEM / "appliance-update-version", release.Id());
  Save(SYSTEM / "appliance-revision", release.revision + "\n");
  assert(Run(false).message == "Up to date");
  Save(SYSTEM / "appliance-update-version", std::to_string(release.number + 1));
  assert(Run(false).delay < 24h);
}
