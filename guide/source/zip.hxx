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

namespace guide
{
struct ZipEntry
{
    OString aName;
    OString aData;
    bool bStore = false;
};

bool ReadZip(const OString& rBytes, std::vector<ZipEntry>& rEntries, OUString& rError);
bool WriteZip(const std::vector<ZipEntry>& rEntries, OString& rOut, OUString& rError);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
