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
enum class TopicStatus : sal_Int32
{
    Draft = 0,
    Done = 1
};

bool IsValidTopicId(const OUString& rId);

struct GuideTopic
{
    OUString aId;
    OUString aTitle;
    OUString aParent;
    OUString aContent;
    OUString aKeywords;
    OUString aDescription;
    TopicStatus eStatus = TopicStatus::Draft;
    bool bExcluded = false;
};

struct GuideProjectSettings
{
    OUString aTitle;
    OUString aVersion = u"1.0"_ustr;
    OUString aAuthor;
    OUString aLanguage = u"en"_ustr;
    OUString aStartTopic;
    OUString aTemplate = u"classic"_ustr;
    OUString aCustomCss;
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
    void SetUrl(const OUString& rUrl) { msUrl = rUrl; }
    OUString DisplayName() const;
    OUString ProjectTitle() const;
    bool IsModified() const { return mbModified; }
    void SetModified(bool bModified) { mbModified = bModified; }

    const GuideProjectSettings& Settings() const { return maSettings; }
    GuideProjectSettings& Settings() { return maSettings; }

    std::vector<GuideTopic>& Topics() { return maTopics; }
    const std::vector<GuideTopic>& Topics() const { return maTopics; }
    GuideTopic* Find(const OUString& rId);
    const GuideTopic* Find(const OUString& rId) const;
    void RemoveWithChildren(const OUString& rId);
    void ClearTopics();
    OUString NewId();
    bool RenameTopicId(const OUString& rOldId, const OUString& rNewId, OUString& rError);
    bool MoveTopicUp(const OUString& rId);
    bool MoveTopicDown(const OUString& rId);
    bool PromoteTopic(const OUString& rId);
    bool DemoteTopic(const OUString& rId);
    OUString DuplicateTopic(const OUString& rId);
    bool MoveTopicTo(const OUString& rId, const OUString& rNewParent, sal_Int32 nIndex);
    bool CanMoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                              bool bAfter) const;
    bool MoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto, bool bAfter);

    const std::map<OUString, OString>& Assets() const { return maAssets; }
    std::map<OUString, OString>& Assets() { return maAssets; }
    const OString* FindAsset(const OUString& rPath) const;
    OUString AddAsset(const OString& rData, const OUString& rSuggestedName);
    bool ReadCustomCss(OString& rData) const;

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
    GuideProjectSettings maSettings;
    OUString msUrl;
    bool mbModified = false;
    sal_Int32 mnNextId = 1;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
