/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

namespace weld
{
class Window;
}

namespace scribe
{
class EditorPanel;

/// Window > Windows...: every open tab as a table of names and paths, and what can
/// be done to the ones chosen -- bring one forward, write it, close it.  The menu
/// names the first nine and this is where the rest are reached; the row is the
/// whole tab rather than a name, because the work is done here on the spot.
///
/// Asked of the panel rather than of the document manager, because the tabs are the
/// panel's pages: which ones there are, in what order, and which of them holds
/// something not written down yet is answered by no one else.
void RunWindowsDialog(weld::Window* pParent, EditorPanel& rPanel);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
