/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "optionspage.hxx"

#include <rtl/ustring.hxx>

#include <span>

namespace weld { class Window; }

namespace code
{
/// The options dialog: the tree of groups down the left, the chosen group's
/// settings on the right, and a search box over the tree (the shape Tools >
/// Options of the office applications has, replacing the cui-hosted options tree
/// for these applications).  The settings live in settings.json and
/// visual-<toolkit>.json (settings.hxx); the dialog reads them, and writes them back when it is
/// closed with OK.  Returns true then, so the caller can refresh what shows
/// the settings.
///
/// The pages and the dialog's own .ui are named by the caller, because the tree
/// of choices belongs to the application: "Code" opens its own
/// (GetOptionsPages()) and "Scribe" opens its own.
bool RunOptionsDialog(weld::Window* pParent, std::span<const OptionsPageInfo> aPages,
                      const OUString& rDialogUiFile);

/// Code's own pages, in code/ui/optionsdialog.ui.
bool RunOptionsDialog(weld::Window* pParent);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
