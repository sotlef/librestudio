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

namespace code
{
/// What the start window was left with.
enum class StartAction
{
    /// the window was closed: the application ends
    Quit,
    /// "Continue without code": the IDE with nothing open
    Continue,
    /// a project of the recent list: aUrl
    OpenRecent,
    /// "Open a project or solution": the shell asks which
    OpenProject,
    /// "Open a local folder": the shell asks which
    OpenFolder,
};

struct StartChoice
{
    StartAction eAction = StartAction::Quit;
    OUString aUrl;
};

/// The window that comes first, as the one of Visual Studio does: the
/// recently opened projects on the left (Today, This week, Older, with a
/// filter), the ways to start on the right.  It is shown before the IDE
/// exists, so it only chooses; the choice is carried out afterwards.
StartChoice RunStartWindow();
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
