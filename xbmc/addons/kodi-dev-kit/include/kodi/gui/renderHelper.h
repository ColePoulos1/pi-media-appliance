/*
 *  Copyright (C) 2005-2019 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "../AddonBase.h"

#ifdef __cplusplus

namespace kodi
{
namespace gui
{
struct ATTR_DLL_LOCAL IRenderHelper
{
  virtual ~IRenderHelper() = default;
  virtual bool Init() = 0;
  virtual void Begin() = 0;
  virtual void End() = 0;
}; /* class IRenderHelper */
} /* namespace gui */
} /* namespace kodi */

/*
 * Default background GUI render helper class
 */
namespace kodi
{
namespace gui
{
struct ATTR_DLL_LOCAL CRenderHelperStub : public IRenderHelper
{
  bool Init() override { return true; }
  void Begin() override {}
  void End() override {}
}; /* class CRenderHelperStub */

using CRenderHelper = CRenderHelperStub;

inline std::shared_ptr<IRenderHelper> ATTR_DLL_LOCAL GetRenderHelper()
{
  using namespace ::kodi::addon;
  if (static_cast<CAddonBase*>(CPrivateBase::m_interface->addonBase)->m_renderHelper)
    return static_cast<CAddonBase*>(CPrivateBase::m_interface->addonBase)->m_renderHelper;

  std::shared_ptr<kodi::gui::IRenderHelper> renderHelper(new CRenderHelper());
  if (!renderHelper->Init())
    return nullptr;

  static_cast<CAddonBase*>(CPrivateBase::m_interface->addonBase)->m_renderHelper =
      renderHelper; // Hold on base for other types
  return renderHelper;
}

} /* namespace gui */
} /* namespace kodi */

#endif /* __cplusplus */
