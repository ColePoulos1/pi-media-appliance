/*
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "threads/IRunnable.h"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace KODI::APPLIANCE::NETWORK
{
struct Service
{
  std::string path;
  std::string name;
  std::string state;
  bool wifi{false};
  bool saved{false};
  bool immutable{false};

  bool Connected() const { return state == "ready" || state == "online"; }
  bool Connecting() const { return state == "association" || state == "configuration"; }
  bool CanForget() const { return wifi && saved && !immutable; }
};

enum class Action
{
  SCAN,
  LIST,
  CONNECT,
  DISCONNECT,
  FORGET
};

enum class Result
{
  SUCCESS,
  FAILED,
  INVALID_KEY,
  CANCELLED
};

using Prompt = std::function<bool(const std::string& field, std::string& value)>;

// One private bus connection per operation. Only Connect needs an input agent.
class Request : public IRunnable
{
public:
  explicit Request(Action action, std::string path = {}, Prompt prompt = {});

  void Run() override;
  void Cancel() override { m_cancelled = true; }

  Result result{Result::FAILED};
  std::vector<Service> services;

private:
  Action m_action;
  std::string m_path;
  Prompt m_prompt;
  std::atomic<bool> m_cancelled{false};
};
} // namespace KODI::APPLIANCE::NETWORK
