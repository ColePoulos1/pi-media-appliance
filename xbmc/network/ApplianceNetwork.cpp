/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "ApplianceNetwork.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <string_view>
#include <thread>
#include <utility>

#include <dbus/dbus.h>

using namespace std::chrono_literals;

namespace KODI::APPLIANCE::NETWORK
{
namespace
{
constexpr auto MANAGER = "net.connman.Manager";
constexpr auto SERVICE = "net.connman.Service";
constexpr auto TECHNOLOGY = "net.connman.Technology";
constexpr auto AGENT = "net.connman.Agent";
constexpr auto AGENT_PATH = "/coldi/network";
using Message = std::unique_ptr<DBusMessage, decltype(&dbus_message_unref)>;

Message Method(const char* path, const char* interface, const char* method)
{
  return {dbus_message_new_method_call("net.connman", path, interface, method), dbus_message_unref};
}

bool Success(const Message& reply)
{
  return reply && dbus_message_get_type(reply.get()) == DBUS_MESSAGE_TYPE_METHOD_RETURN;
}

std::string_view Text(DBusMessageIter& iter)
{
  const char* value;
  dbus_message_iter_get_basic(&iter, &value);
  return value;
}

// Both GetServices and GetTechnologies return a(oa{sv}). Only read the properties
// used by Connections. In particular, never copy credential metadata from the bus.
template<typename Visitor>
void Properties(DBusMessageIter& iter, Visitor visit)
{
  DBusMessageIter entries;
  dbus_message_iter_recurse(&iter, &entries);
  while (dbus_message_iter_get_arg_type(&entries) == DBUS_TYPE_DICT_ENTRY)
  {
    DBusMessageIter pair;
    dbus_message_iter_recurse(&entries, &pair);
    const auto key = Text(pair);
    dbus_message_iter_next(&pair);
    DBusMessageIter value;
    dbus_message_iter_recurse(&pair, &value);
    visit(key, value);
    dbus_message_iter_next(&entries);
  }
}

template<typename Visitor>
bool Objects(const Message& reply, Visitor visit)
{
  if (!Success(reply) || !dbus_message_has_signature(reply.get(), "a(oa{sv})"))
    return false;
  DBusMessageIter iter, rows;
  dbus_message_iter_init(reply.get(), &iter);
  dbus_message_iter_recurse(&iter, &rows);
  while (dbus_message_iter_get_arg_type(&rows) == DBUS_TYPE_STRUCT)
  {
    DBusMessageIter fields;
    dbus_message_iter_recurse(&rows, &fields);
    const std::string path{Text(fields)};
    dbus_message_iter_next(&fields);
    visit(path, fields);
    dbus_message_iter_next(&rows);
  }
  return true;
}

bool Boolean(DBusMessageIter& value)
{
  dbus_bool_t result = false;
  if (dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_BOOLEAN)
    dbus_message_iter_get_basic(&value, &result);
  return result;
}

class ConnMan
{
public:
  ConnMan(std::atomic<bool>& cancelled, const Prompt& prompt, const std::string& path)
    : m_cancelled(cancelled), m_prompt(prompt), m_path(path)
  {
    if (m_bus)
      dbus_connection_set_exit_on_disconnect(m_bus, false);
  }

  ~ConnMan()
  {
    // Closing this private connection also unregisters its temporary agent,
    // even if Back interrupted registration or the daemon stopped responding.
    if (m_bus)
    {
      dbus_connection_close(m_bus);
      dbus_connection_unref(m_bus);
    }
  }

  Result Execute(Action action, std::vector<Service>& services);

private:
  Message Call(Message message, std::chrono::seconds timeout = 5s);
  void Scan();
  bool List(std::vector<Service>& services);
  Result Connect();
  void HandleAgent(DBusMessage* request);
  bool RequestInput(DBusMessageIter& fields, DBusMessage* reply);

  DBusConnection* const m_bus{dbus_bus_get_private(DBUS_BUS_SYSTEM, nullptr)};
  std::atomic<bool>& m_cancelled;
  const Prompt& m_prompt;
  const std::string& m_path;
  std::string m_owner;
  std::string m_passphrase;
  bool m_invalidKey{false};
};

// Connect doesn't finish until we have answered RequestInput and ReportError.
// Pump only this request's private connection, with short waits so Back works
// during an association, scan or timeout.
Message ConnMan::Call(Message message, std::chrono::seconds timeout)
{
  dbus_uint32_t serial;
  if (message && !m_cancelled && dbus_connection_send(m_bus, message.get(), &serial))
  {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!m_cancelled && std::chrono::steady_clock::now() < deadline)
    {
      Message incoming{dbus_connection_pop_message(m_bus), dbus_message_unref};
      if (!incoming)
      {
        if (!dbus_connection_read_write(m_bus, 50))
          break;
        continue;
      }
      if (dbus_message_get_reply_serial(incoming.get()) == serial &&
          (m_owner.empty() || dbus_message_has_sender(incoming.get(), m_owner.c_str()) ||
           dbus_message_has_sender(incoming.get(), DBUS_SERVICE_DBUS)))
        return incoming;
      if (!m_owner.empty() && dbus_message_has_sender(incoming.get(), m_owner.c_str()) &&
          dbus_message_has_path(incoming.get(), AGENT_PATH) &&
          dbus_message_has_interface(incoming.get(), AGENT) &&
          dbus_message_get_type(incoming.get()) == DBUS_MESSAGE_TYPE_METHOD_CALL)
        HandleAgent(incoming.get());
    }
  }
  return {nullptr, dbus_message_unref};
}

void ConnMan::Scan()
{
  Objects(Call(Method("/", MANAGER, "GetTechnologies")),
          [&](const std::string& path, DBusMessageIter& fields)
          {
            bool wifi = false;
            bool powered = false;
            Properties(fields, [&](std::string_view key, DBusMessageIter& value)
            {
              if (key == "Type" && dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_STRING)
                wifi = Text(value) == "wifi";
              else if (key == "Powered")
                powered = Boolean(value);
            });
            if (!wifi)
              return;

            if (!powered)
            {
              auto power = Method(path.c_str(), TECHNOLOGY, "SetProperty");
              DBusMessageIter args, variant;
              dbus_message_iter_init_append(power.get(), &args);
              const char* property = "Powered";
              const dbus_bool_t enabled = true;
              dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &property);
              dbus_message_iter_open_container(&args, DBUS_TYPE_VARIANT, "b", &variant);
              dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &enabled);
              dbus_message_iter_close_container(&args, &variant);
              Call(std::move(power));
            }
            // Cached services and Ethernet are still usable if scanning fails.
            Call(Method(path.c_str(), TECHNOLOGY, "Scan"), 30s);
          });
}

bool ConnMan::List(std::vector<Service>& services)
{
  return Objects(Call(Method("/", MANAGER, "GetServices")),
                 [&](const std::string& path, DBusMessageIter& fields)
  {
    Service row;
    row.path = path;
    std::string type;
    Properties(fields, [&](std::string_view key, DBusMessageIter& value)
    {
      if (key == "Favorite")
        row.saved = Boolean(value);
      else if (key == "Immutable")
        row.immutable = Boolean(value);
      else if (dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_STRING)
      {
        if (key == "Type")
          type = Text(value);
        else if (key == "Name")
          row.name = Text(value);
        else if (key == "State")
          row.state = Text(value);
      }
    });
    row.wifi = type == "wifi";
    if (row.wifi || type == "ethernet")
      services.emplace_back(std::move(row));
  });
}

bool ConnMan::RequestInput(DBusMessageIter& fields, DBusMessage* reply)
{
  std::vector<std::string> keys;
  Properties(fields, [&](std::string_view key, DBusMessageIter&)
  {
    if (key == "Name" || key == "Identity" || key == "Passphrase" || key == "Username" ||
        key == "Password")
      keys.emplace_back(key);
  });
  if (keys.empty() || !m_prompt)
    return false;

  DBusMessageIter root, entries;
  dbus_message_iter_init_append(reply, &root);
  dbus_message_iter_open_container(&root, DBUS_TYPE_ARRAY, "{sv}", &entries);
  for (const auto& field : keys)
  {
    const bool passwordOnly = field == "Passphrase" && keys.size() == 1;
    std::string value;
    if (passwordOnly && !m_passphrase.empty())
      value = m_passphrase;
    else if (m_cancelled || !m_prompt(field, value) || value.empty() || m_cancelled)
    {
      dbus_message_iter_abandon_container(&root, &entries);
      m_cancelled = true;
      return false;
    }
    if (passwordOnly)
      m_passphrase = value;

    const char* key = field.c_str();
    const char* text = value.c_str();
    DBusMessageIter pair, variant;
    dbus_message_iter_open_container(&entries, DBUS_TYPE_DICT_ENTRY, nullptr, &pair);
    dbus_message_iter_append_basic(&pair, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&pair, DBUS_TYPE_VARIANT, "s", &variant);
    dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &text);
    dbus_message_iter_close_container(&pair, &variant);
    dbus_message_iter_close_container(&entries, &pair);
  }
  dbus_message_iter_close_container(&root, &entries);
  return true;
}

void ConnMan::HandleAgent(DBusMessage* request)
{
  Message reply{dbus_message_new_method_return(request), dbus_message_unref};
  DBusMessageIter args;
  bool handled = false;
  if (dbus_message_iter_init(request, &args) &&
      dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_OBJECT_PATH && Text(args) == m_path &&
      dbus_message_iter_next(&args))
  {
    if (dbus_message_has_member(request, "RequestInput") &&
        dbus_message_has_signature(request, "oa{sv}"))
      handled = RequestInput(args, reply.get());
    else if (dbus_message_has_member(request, "ReportError") &&
             dbus_message_has_signature(request, "os"))
    {
      m_invalidKey = Text(args) == "invalid-key";
      handled = true;
    }
  }
  else if (dbus_message_has_member(request, "Cancel") || dbus_message_has_member(request, "Release"))
  {
    m_cancelled = true;
    handled = true;
  }

  if (!handled)
    reply.reset(dbus_message_new_error(request, "net.connman.Agent.Error.Canceled", "Cancelled"));
  dbus_connection_send(m_bus, reply.get(), nullptr);
  dbus_connection_flush(m_bus);
}

Result ConnMan::Connect()
{
  auto registration = Method("/", MANAGER, "RegisterAgent");
  dbus_message_append_args(registration.get(), DBUS_TYPE_OBJECT_PATH, &AGENT_PATH, DBUS_TYPE_INVALID);
  auto registered = Call(std::move(registration));
  if (!Success(registered) || !dbus_message_get_sender(registered.get()))
    return Result::FAILED;
  m_owner = dbus_message_get_sender(registered.get());

  for (int attempt = 0; attempt < 2; ++attempt)
  {
    m_invalidKey = false;
    if (m_cancelled)
      return Result::CANCELLED;
    // Only the daemon that registered the agent may receive this request
    // or its cancellation. A restarted daemon has a different unique name.
    auto connect = Method(m_path.c_str(), SERVICE, "Connect");
    dbus_message_set_destination(connect.get(), m_owner.c_str());
    auto reply = Call(std::move(connect), 245s);
    if (!reply)
    {
      // Dropping the D-Bus client alone would leave a pending association.
      auto abort = Method(m_path.c_str(), SERVICE, "Disconnect");
      dbus_message_set_destination(abort.get(), m_owner.c_str());
      dbus_connection_send(m_bus, abort.get(), nullptr);
      dbus_connection_flush(m_bus);
      return Result::FAILED;
    }
    if (Success(reply) || dbus_message_is_error(reply.get(), "net.connman.Error.AlreadyConnected") ||
        dbus_message_is_error(reply.get(), "net.connman.Error.InProgress"))
      return Result::SUCCESS;

    // ConnMan can report OperationTimeout while switching away from another
    // Wi-Fi network, or invalid-key on the Pi's first association. Recheck
    // this service after the transition and retry only once, without retyping.
    if (attempt != 0 || !((m_invalidKey && !m_passphrase.empty()) ||
                          dbus_message_is_error(reply.get(), "net.connman.Error.OperationTimeout")))
      break;
    for (int i = 0; i < 20 && !m_cancelled; ++i)
      std::this_thread::sleep_for(50ms);
    std::vector<Service> services;
    if (!List(services))
      break;
    const auto row = std::find_if(services.begin(), services.end(),
                                  [&](const auto& service) { return service.path == m_path; });
    if (row == services.end())
      break;
    if (row->Connected() || row->Connecting())
      return Result::SUCCESS;
    if (row->state != "idle" && row->state != "failure")
      break;
  }
  return m_invalidKey ? Result::INVALID_KEY : Result::FAILED;
}

Result ConnMan::Execute(Action action, std::vector<Service>& services)
{
  if (!m_bus)
    return Result::FAILED;
  if (action == Action::SCAN || action == Action::LIST)
  {
    if (action == Action::SCAN)
      Scan();
    return List(services) ? Result::SUCCESS : Result::FAILED;
  }
  if (!dbus_validate_path(m_path.c_str(), nullptr))
    return Result::FAILED;
  if (action == Action::CONNECT)
    return Connect();
  auto reply = Call(Method(m_path.c_str(), SERVICE, action == Action::FORGET ? "Remove" : "Disconnect"));
  return Success(reply) ? Result::SUCCESS : Result::FAILED;
}
} // namespace

Request::Request(Action action, std::string path, Prompt prompt)
  : m_action(action), m_path(std::move(path)), m_prompt(std::move(prompt))
{
}

void Request::Run()
{
  ConnMan client(m_cancelled, m_prompt, m_path);
  result = client.Execute(m_action, services);
  if (m_cancelled)
    result = Result::CANCELLED;
}
} // namespace KODI::APPLIANCE::NETWORK
