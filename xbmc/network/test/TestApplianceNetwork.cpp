/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

// Standalone host fixture. GTestDBus runs a private daemon so no test can alter
// the host's actual network. GIO is only used to emulate ConnMan in this test.
// From the repository root:
// flags=$(pkg-config --cflags --libs dbus-1 gio-2.0)
// g++ -std=c++17 -Ixbmc xbmc/network/{ApplianceNetwork,test/TestApplianceNetwork}.cpp $flags -pthread -o /tmp/test-network
// /tmp/test-network

#include "network/ApplianceNetwork.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <string_view>
#include <thread>

#include <gio/gio.h>

using namespace KODI::APPLIANCE::NETWORK;

namespace
{
constexpr auto WIFI = "/net/connman/service/wifi_fixture";
constexpr auto TECH = "/net/connman/technology/wifi";
constexpr auto METHODS = R"xml(
<node>
  <interface name="net.connman.Manager">
    <method name="GetTechnologies"><arg type="a(oa{sv})" direction="out"/></method>
    <method name="GetServices"><arg type="a(oa{sv})" direction="out"/></method>
    <method name="RegisterAgent"><arg type="o" direction="in"/></method>
  </interface>
  <interface name="net.connman.Technology">
    <method name="SetProperty"><arg type="s"/><arg type="v"/></method>
    <method name="Scan"/>
  </interface>
  <interface name="net.connman.Service">
    <method name="Connect"/>
    <method name="Disconnect"/>
    <method name="Remove"/>
  </interface>
</node>)xml";

enum class Scenario
{
  SAVED,
  UNRELATED_INPUT,
  CANCEL_AGENT,
  SWITCH,
  TRANSIENT,
  WRONG_KEY,
  CANCEL_INPUT,
  CANCEL_WAIT
};
std::atomic<Scenario> scenario{Scenario::SWITCH};
std::atomic<int> attempts{0}, scans{0}, power{0}, disconnects{0}, removals{0};
std::string agent;
std::string owner;

GVariant* Parse(const char* text)
{
  auto value = g_variant_parse(nullptr, text, nullptr, nullptr, nullptr);
  assert(value);
  return value;
}

void ExpectValue(GVariant* value, const char* expected)
{
  auto parsed = Parse(expected);
  assert(value && g_variant_equal(value, parsed));
  g_variant_unref(parsed);
}

void Handle(GDBusConnection* bus,
            const char* sender,
            const char*,
            const char*,
            const char* method,
            GVariant* args,
            GDBusMethodInvocation* invocation,
            void*)
{
  const auto test = scenario.load();
  const std::string_view name{method};
  GVariant* response = nullptr;
  if (name == "GetTechnologies")
    response = Parse("([(objectpath '/net/connman/technology/wifi',"
                     " {'Type': <'wifi'>, 'Powered': <false>})],)");
  else if (name == "SetProperty")
  {
    ExpectValue(args, "('Powered', <true>)");
    ++power;
  }
  else if (name == "Scan")
    ++scans;
  else if (name == "GetServices")
    response = Parse("([(objectpath '/wired', {'Type': <'ethernet'>, 'State': <'ready'>}),"
                     "(objectpath '/net/connman/service/wifi_fixture', {'Type': <'wifi'>,"
                     " 'Name': <'Example'>, 'Favorite': <true>, 'State': <'idle'>}),"
                     "(objectpath '/vpn', {'Type': <'vpn'>})],)");
  else if (name == "RegisterAgent")
  {
    const char* path;
    g_variant_get(args, "(&o)", &path);
    agent = path;
    owner = sender;
  }
  else if (name == "Remove")
    ++removals;
  else if (name == "Disconnect")
    ++disconnects;
  else if (name == "Connect")
  {
    assert(sender == owner && !agent.empty());
    ++attempts;
    if (test == Scenario::SAVED)
    {
      g_dbus_method_invocation_return_value(invocation, nullptr);
      return;
    }
    if (test == Scenario::CANCEL_WAIT)
    {
      g_object_unref(invocation);
      return;
    }
    if (test == Scenario::SWITCH && attempts == 1)
    {
      g_dbus_method_invocation_return_dbus_error(
          invocation, "net.connman.Error.OperationTimeout", "Switching Wi-Fi");
      return;
    }

    const auto call = [&](const char* member, GVariant* parameters)
    {
      return g_dbus_connection_call_sync(bus, sender, agent.c_str(), "net.connman.Agent",
                                         member, parameters, nullptr, G_DBUS_CALL_FLAGS_NONE,
                                         2000, nullptr, nullptr);
    };
    if (test == Scenario::CANCEL_AGENT)
    {
      auto ack = call("Cancel", nullptr);
      assert(ack);
      g_variant_unref(ack);
      g_object_unref(invocation);
      return;
    }
    if (test == Scenario::UNRELATED_INPUT)
    {
      auto wrongService = call("RequestInput",
                               Parse("(objectpath '/net/connman/service/another_wifi',"
                                     " {'Passphrase': <{'Type': <'psk'>}>})"));
      assert(!wrongService);
      g_dbus_method_invocation_return_dbus_error(invocation, "net.connman.Error.Failed", "Failed");
      return;
    }
    auto result = call("RequestInput",
                       Parse("(objectpath '/net/connman/service/wifi_fixture',"
                             " {'Passphrase': <{'Type': <'psk'>}>, 'WPS': <{'Type': <'wpspin'>}>})"));
    if (test == Scenario::CANCEL_INPUT)
    {
      assert(!result);
      g_dbus_method_invocation_return_dbus_error(
          invocation, "net.connman.Error.OperationAborted", "Cancelled");
      return;
    }

    ExpectValue(result, "({'Passphrase': <'synthetic'>},)");
    g_variant_unref(result);
    if (test == Scenario::WRONG_KEY || (test == Scenario::TRANSIENT && attempts == 1))
    {
      auto ack = call("ReportError", g_variant_new("(os)", WIFI, "invalid-key"));
      assert(ack);
      g_variant_unref(ack);
      g_dbus_method_invocation_return_dbus_error(invocation, "net.connman.Error.Failed", "Failed");
      return;
    }
  }
  else
    assert(false);
  g_dbus_method_invocation_return_value(invocation, response);
}
} // namespace

int main()
{
  auto daemon = g_test_dbus_new(G_TEST_DBUS_NONE);
  g_test_dbus_up(daemon);
  g_setenv("DBUS_SYSTEM_BUS_ADDRESS", g_test_dbus_get_bus_address(daemon), true);
  auto bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  assert(bus);
  const GDBusInterfaceVTable handlers{Handle, nullptr, nullptr, {}};
  auto info = g_dbus_node_info_new_for_xml(METHODS, nullptr);
  const char* paths[]{"/", TECH, WIFI};
  for (unsigned i = 0; i < 3; ++i)
    assert(g_dbus_connection_register_object(bus, paths[i], info->interfaces[i], &handlers, nullptr,
                                             nullptr, nullptr));
  auto result = g_dbus_connection_call_sync(
      bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
      g_variant_new("(su)", "net.connman", 0), nullptr, G_DBUS_CALL_FLAGS_NONE, 2000, nullptr, nullptr);
  assert(result);
  g_variant_unref(result);
  auto loop = g_main_loop_new(nullptr, false);
  std::thread server([&] { g_main_loop_run(loop); });

  Request scan(Action::SCAN);
  scan.Run();
  assert(scan.result == Result::SUCCESS && power == 1 && scans == 1 && scan.services.size() == 2);
  assert(scan.services[0].Connected() && !scan.services[0].CanForget());
  assert(scan.services[1].name == "Example" && scan.services[1].path == WIFI);
  assert(!scan.services[1].Connected() && scan.services[1].CanForget());
  scan.services[1].immutable = true;
  assert(!scan.services[1].CanForget());

  Request disconnect(Action::DISCONNECT, WIFI);
  disconnect.Run();
  assert(disconnect.result == Result::SUCCESS && disconnects == 1);
  Request remove(Action::FORGET, WIFI);
  remove.Run();
  assert(remove.result == Result::SUCCESS && removals == 1);

  for (auto test : {Scenario::SAVED, Scenario::UNRELATED_INPUT, Scenario::CANCEL_AGENT})
  {
    scenario = test;
    attempts = 0;
    Request connect(Action::CONNECT, WIFI, [](const std::string&, std::string&)
    {
      assert(false && "must not prompt for these calls");
      return false;
    });
    connect.Run();
    const auto expected = test == Scenario::SAVED ? Result::SUCCESS
                          : test == Scenario::CANCEL_AGENT ? Result::CANCELLED
                                                           : Result::FAILED;
    assert(connect.result == expected && attempts == 1);
  }

  for (auto test : {Scenario::SWITCH, Scenario::TRANSIENT, Scenario::WRONG_KEY, Scenario::CANCEL_INPUT})
  {
    scenario = test;
    attempts = 0;
    int prompts = 0;
    Request connect(Action::CONNECT, WIFI, [&](const std::string& key, std::string& value)
    {
      assert(key == "Passphrase");
      ++prompts;
      value = "synthetic";
      return test != Scenario::CANCEL_INPUT;
    });
    connect.Run();
    assert(prompts == 1);
    if (test == Scenario::CANCEL_INPUT)
      assert(connect.result == Result::CANCELLED && attempts == 1);
    else
    {
      assert(attempts == 2);
      assert(connect.result == (test == Scenario::WRONG_KEY ? Result::INVALID_KEY : Result::SUCCESS));
    }
  }

  scenario = Scenario::CANCEL_WAIT;
  attempts = 0;
  Request pending(Action::CONNECT, WIFI);
  std::thread worker([&] { pending.Run(); });
  for (int i = 0; i < 500 && attempts == 0; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  assert(attempts == 1);
  pending.Cancel();
  worker.join();
  assert(pending.result == Result::CANCELLED);
  Request list(Action::LIST);
  list.Run();
  assert(list.result == Result::SUCCESS && scans == 1 && disconnects == 4);

  g_main_loop_quit(loop);
  server.join();
  g_main_loop_unref(loop);
  g_dbus_node_info_unref(info);
  g_object_unref(bus);
  g_test_dbus_down(daemon);
  g_object_unref(daemon);
}
