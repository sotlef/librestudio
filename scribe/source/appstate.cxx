/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "appstate.hxx"

#include "store.hxx"

#include <algorithm>

namespace scribe
{
namespace
{
OUString g_aCurrentTabUrl;
const TabAccess* g_pTabAccess = nullptr;
std::vector<OUString> g_aClosedFiles;
}

const OUString& CurrentTabUrl() { return g_aCurrentTabUrl; }

void SetCurrentTabUrl(const OUString& rUrl) { g_aCurrentTabUrl = rUrl; }

void SetTabAccess(const TabAccess* pAccess) { g_pTabAccess = pAccess; }

const TabAccess* GetTabAccess() { return g_pTabAccess; }

void NoteClosedFile(const OUString& rUrl)
{
    if (rUrl.isEmpty() || IsUntitledUrl(rUrl))
        return;
    std::erase_if(g_aClosedFiles, [&](const OUString& rEntry) { return rEntry == rUrl; });
    g_aClosedFiles.insert(g_aClosedFiles.begin(), rUrl);
}

bool TakeLastClosedFile(OUString& rUrl)
{
    if (g_aClosedFiles.empty())
        return false;
    rUrl = g_aClosedFiles.front();
    g_aClosedFiles.erase(g_aClosedFiles.begin());
    return true;
}

void ForgetClosedFile(const OUString& rUrl)
{
    if (!rUrl.isEmpty())
        std::erase_if(g_aClosedFiles, [&](const OUString& rEntry) { return rEntry == rUrl; });
}

bool HasClosedFiles() { return !g_aClosedFiles.empty(); }

void ClearClosedFiles() { g_aClosedFiles.clear(); }
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
