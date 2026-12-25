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

#include <vector>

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

/// One tab of the strip, in the two words the Window menu asks it for: what it
/// is called, and whether it holds something not written down yet.
struct TabEntry
{
    OUString aUrl;
    OUString aLabel;
    bool bModified = false;
};

/// The running panel's two answers about its tabs, for that menu.
///
/// The same arrangement as CurrentTabUrl above, for the same reason and with one
/// more: the tabs are the panel's, listed in the order of the strip, and whether
/// one of them is changed is something only the panel knows (an untitled tab
/// counts as changed while it holds any text, and a background tab's editor is
/// what holds its latest text, not the document).  So the menu asks the panel
/// rather than the document manager.  It cannot name the panel's class, which
/// belongs to the executable, so what it holds is a function and the object the
/// function belongs to: plain data, which crosses the two images the way the tab
/// that is showing does.
///
/// The panel hands both over when it is made and takes them back when it goes, so
/// a menu opened over a window that is gone is asked nothing at all.
struct TabAccess
{
    void* mpPanel;
    std::vector<TabEntry> (*mpList)(void*);
    void (*mpShow)(void*, const OUString&);
};

/// Installs the answers of the panel that is up, or withdraws them with null.
void SetTabAccess(const TabAccess* pAccess);
/// Those answers, or null when no panel is up.  Main thread only, like the menus
/// that read it.
const TabAccess* GetTabAccess();

/// The files whose tabs were closed, newest first: what File > Recent Files >
/// Open Last Closed File reopens, one per press.  A real file only -- an untitled
/// tab's scratch file is gone once its tab is closed -- and each URL once, so
/// closing the same file again moves it to the front instead of filling the list
/// with copies.  Kept for the running application: the next start has no closed
/// tabs to reopen.
///
/// Both the shell (which notes a close in the executable) and the Recent Files
/// menu (in scribeui) read it, which is why it lives in this shared library
/// beside the tab that is showing rather than in the panel.
void NoteClosedFile(const OUString& rUrl);
/// Takes the newest closed file off the list; false when there is none.
bool TakeLastClosedFile(OUString& rUrl);
/// Drops rUrl from the list: a closed tab whose file was deleted, renamed away
/// or opened again by another route is no longer waiting to be brought back.
void ForgetClosedFile(const OUString& rUrl);
/// Whether Open Last Closed File has anything to reopen.
bool HasClosedFiles();
/// Forgets every closed file, as Clear List does.
void ClearClosedFiles();
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
