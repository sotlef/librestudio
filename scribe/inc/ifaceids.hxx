/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <sfx2/shell.hxx>

// Scribe's own pair, right above "Code"'s (code/inc/ifaceids.hxx takes 500 and
// 501; the highest upstream constant is SVX_INTERFACE_FORM_SH == 410).  The two
// applications are separate processes, but these ids go into headers every
// module could include, so they do not overlap -- same reasoning as for the
// slot ids in scribe/inc/scribeids.hxx.
constexpr auto SCRIBE_INTERFACE_DOCSH  = SfxInterfaceId(510);
constexpr auto SCRIBE_INTERFACE_VIEWSH = SfxInterfaceId(511);

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
