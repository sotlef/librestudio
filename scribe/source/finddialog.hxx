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

/// Edit > Find... / Replace...: the dialog of the search in the tab that is
/// showing.  It searches and replaces while it stays open, keeping the last
/// search and replace texts in the editor's settings so that the commands that
/// repeat the last search, and the dialog when opened again, start there.
void RunFindDialog(weld::Window* pParent, EditorPanel& rPanel, bool bReplace);
}
