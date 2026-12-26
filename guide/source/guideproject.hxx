/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "guidetypes.hxx"

#include <rtl/strbuf.hxx>
#include <rtl/ustring.hxx>

#include <map>
#include <vector>

namespace guide
{
struct GuideTopic
{
    OUString aId;
    OUString aTitle;
    OUString aParent;
    OUString aContent;
};

struct GuideSnippet
{
    OUString aId;
    OUString aTitle;
    OUString aContent;
};

class GuideProject
{
public:
    GuideProject();

    void Reset();
    bool Load(const OUString& rUrl, OUString& rError);
    bool Save(const OUString& rUrl, OUString& rError);

    static bool IsFolderUrl(const OUString& rUrl);

    const OUString& Url() const { return msUrl; }
    OUString DisplayName() const;
    bool IsModified() const { return mbModified; }
    void SetModified(bool bModified) { mbModified = bModified; }

    std::vector<GuideTopic>& Topics() { return maTopics; }
    const std::vector<GuideTopic>& Topics() const { return maTopics; }
    GuideTopic* Find(const OUString& rId);
    const GuideTopic* Find(const OUString& rId) const;
    void RemoveWithChildren(const OUString& rId);
    OUString NewId();

    const std::map<OUString, OString>& Assets() const { return maAssets; }
    const OString* FindAsset(const OUString& rPath) const;
    OUString AddAsset(const OString& rData, const OUString& rSuggestedName);

    std::vector<GuideSnippet>& Snippets() { return maSnippets; }
    const std::vector<GuideSnippet>& Snippets() const { return maSnippets; }
    GuideSnippet* FindSnippet(const OUString& rId);
    const GuideSnippet* FindSnippet(const OUString& rId) const;
    GuideSnippet& AddSnippet(const OUString& rTitle, const OUString& rContent);
    void RemoveSnippet(const OUString& rId);

private:
    std::vector<GuideTopic> maTopics;
    std::vector<GuideSnippet> maSnippets;
    std::map<OUString, OString> maAssets;
    OUString msUrl;
    bool mbModified = false;
    sal_Int32 mnNextId = 1;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
