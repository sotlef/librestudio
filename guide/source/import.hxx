/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <rtl/string.hxx>
#include <rtl/ustring.hxx>

#include <vector>

namespace guide
{
struct ImportedTopic
{
    OUString aTitle;
    OUString aContent;
};

struct ImportedAsset
{
    OUString aSource;
    OString aBytes;
};

bool ImportMarkdownTopics(const OUString& rText, const OUString& rFallbackTitle, int nSplitLevel,
                          std::vector<ImportedTopic>& rTopics, OUString& rError);
bool ImportHtmlTopics(const OUString& rHtml, const OUString& rFallbackTitle, int nSplitLevel,
                      std::vector<ImportedTopic>& rTopics, OUString& rError);
bool ImportTopicsFromFile(const OUString& rFileUrl, int nSplitLevel,
                          std::vector<ImportedTopic>& rTopics,
                          std::vector<ImportedAsset>& rAssets, OUString& rError);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
