/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "optionspage.hxx" // code/source: the page base and the tree's node

#include <span>

namespace scribe
{
/// Scribe's pages, in the order they are listed in the tree: what the editor types
/// and how it looks, which is all Scribe has to choose (no projects, no building,
/// no source control -- those are Code's, in code/source/optionspages.cxx).  Passed
/// to the dialog the two applications share, code/source/optionsdialog.hxx.
std::span<const code::OptionsPageInfo> GetOptionsPages();
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
