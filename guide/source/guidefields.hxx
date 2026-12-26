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

namespace guide
{
struct ImageRef
{
    OUString aPath;
    OUString aCaption;
    sal_Int32 nWidthPx = 0;
};

bool IsAnchorUrl(const OUString& rUrl);
bool IsImageUrl(const OUString& rUrl);
OUString EncodeAnchorUrl(const OUString& rName);
bool DecodeAnchorUrl(const OUString& rUrl, OUString& rName);
OUString EncodeImageUrl(const ImageRef& rImage);
bool DecodeImageUrl(const OUString& rUrl, ImageRef& rImage);
OUString PercentEncode(const OUString& rText);
OUString PercentDecode(const OUString& rText);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
