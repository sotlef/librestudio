/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <rtl/ustring.hxx>

namespace scribe
{
/// The tab the user is looking at, for whoever cannot ask the panel.
///
/// The Syntax and Encoding sub-menus are filled by UNO components of their own
/// (a menu controller is instantiated by name through the service manager, which
/// means it lives in a library that the service manager can load -- not in the
/// executable), and that library has no way to reach the EditorPanel of a
/// running Scribe.  So the shell writes the tab that is showing here when it
/// changes and the controllers read it back when a menu opens; the documents
/// themselves, which is what the menus actually need, are reached through the
/// document manager like anyone else's.
///
/// Main thread only, like the panel it copies.  A menu is built on the main
/// thread, which is the only moment anyone reads this.
///
/// Both halves live in one library, scribe/CMakeLists.txt's scribecore, and that
/// library is shared rather than static: writer and reader are in different
/// images, so a static copy would mean the shell storing the answer where the menu
/// cannot see it -- which is what this measured as, a menu with nothing marked.
const OUString& CurrentTabUrl();
void SetCurrentTabUrl(const OUString& rUrl);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
