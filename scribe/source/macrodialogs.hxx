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
#include <sal/types.h>

namespace weld
{
class Widget;
}

namespace scribe
{
/// Macros > Save Recording: the name to keep the last recording under, empty when
/// the user backs out.  The name is what makes a recording outlive the session, so
/// it is asked for rather than invented -- and the count of commands it caught is
/// said here, because that is the moment it is worth knowing.
/// rParent is a weld widget to build the dialog against (EditorPanel::DialogParent).
OUString PickMacroName(weld::Widget* rParent, sal_Int32 nSteps);

/// Macros > Manage Macros: the saved macros listed, with Run and Remove for the
/// one that is chosen.  Returns the name of the macro the user asked to run, empty
/// when they only came to look -- and the running itself is done by the caller,
/// after this window is gone, because commands replayed behind a modal dialog of
/// their own are work the user cannot see happening.
OUString ManageMacros(weld::Widget* rParent);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
