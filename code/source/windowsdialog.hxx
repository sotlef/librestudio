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

namespace code
{
/// Window > Windows...: the open tabs as a table of names and paths, and what
/// can be done with the ones that are chosen -- bring one to the front, save,
/// close.  The dialog works on the editor's tabs directly, as the menu does.
void RunWindowsDialog(weld::Window* pParent);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
