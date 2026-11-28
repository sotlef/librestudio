/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "appstate.hxx"

namespace scribe
{
namespace
{
OUString g_aCurrentTabUrl;
const TabAccess* g_pTabAccess = nullptr;
}

const OUString& CurrentTabUrl() { return g_aCurrentTabUrl; }

void SetCurrentTabUrl(const OUString& rUrl) { g_aCurrentTabUrl = rUrl; }

void SetTabAccess(const TabAccess* pAccess) { g_pTabAccess = pAccess; }

const TabAccess* GetTabAccess() { return g_pTabAccess; }
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
