/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "../content.hxx"
#include "../project.hxx"
#include "project.hxx"

#include <com/sun/star/guide/Block.hpp>
#include <com/sun/star/guide/ProjectSettings.hpp>
#include <com/sun/star/guide/Run.hpp>
#include <com/sun/star/guide/Snippet.hpp>
#include <com/sun/star/guide/TopicTemplate.hpp>
#include <com/sun/star/guide/ParagraphStyle.hpp>
#include <com/sun/star/guide/ListKind.hpp>
#include <com/sun/star/guide/RunKind.hpp>
#include <com/sun/star/guide/TopicStatus.hpp>
#include <com/sun/star/guide/XContent.hpp>
#include <com/sun/star/guide/XProject.hpp>
#include <com/sun/star/guide/XTopic.hpp>
#include <rtl/string.hxx>
#include <rtl/ustring.hxx>

#include <cstring>
#include <string_view>
#include <vector>

namespace guide::services
{
inline std::vector<css::guide::Block>
    BlocksFromSequence(const css::uno::Sequence<css::guide::Block>& rBlocks)
{
    return std::vector<css::guide::Block>(rBlocks.begin(), rBlocks.end());
}

inline css::uno::Sequence<css::guide::Block>
    BlocksToSequence(const std::vector<css::guide::Block>& rBlocks)
{
    return css::uno::Sequence<css::guide::Block>(
        rBlocks.data(), static_cast<sal_Int32>(rBlocks.size()));
}

inline css::uno::Sequence<css::guide::Block> MarkdownToBlocks(const OUString& rMarkdown)
{
    const auto aParas = guide::content::ParseMarkdown(rMarkdown);
    return BlocksToSequence(guide::content::ToBlocks(aParas));
}

inline OUString BlocksToMarkdown(const css::uno::Sequence<css::guide::Block>& rBlocks)
{
    const auto aParas = guide::content::FromBlocks(BlocksFromSequence(rBlocks));
    return guide::content::SerializeMarkdown(aParas);
}

inline css::uno::Sequence<sal_Int8> BytesToSequence(const OString& rData)
{
    const sal_Int32 nLen = rData.getLength();
    css::uno::Sequence<sal_Int8> aResult(nLen);
    if (nLen > 0)
        std::memcpy(aResult.getArray(), rData.getStr(), static_cast<size_t>(nLen));
    return aResult;
}

inline OString SequenceToBytes(const css::uno::Sequence<sal_Int8>& rData)
{
    if (!rData.hasElements())
        return OString();
    return OString(reinterpret_cast<const char*>(rData.getConstArray()), rData.getLength());
}

inline guide::ProjectSettings
    SettingsFromUno(const css::guide::ProjectSettings& rSettings)
{
    guide::ProjectSettings aResult;
    aResult.aTitle = rSettings.Title;
    aResult.aVersion = rSettings.Version;
    aResult.aAuthor = rSettings.Author;
    aResult.aLanguage = rSettings.Language;
    aResult.aStartTopic = rSettings.StartTopic;
    aResult.aTemplate = rSettings.Template;
    aResult.aCustomCss = rSettings.CustomCss;
    return aResult;
}

inline css::guide::ProjectSettings
    SettingsToUno(const guide::ProjectSettings& rSettings)
{
    css::guide::ProjectSettings aResult;
    aResult.Title = rSettings.aTitle;
    aResult.Version = rSettings.aVersion;
    aResult.Author = rSettings.aAuthor;
    aResult.Language = rSettings.aLanguage;
    aResult.StartTopic = rSettings.aStartTopic;
    aResult.Template = rSettings.aTemplate;
    aResult.CustomCss = rSettings.aCustomCss;
    return aResult;
}

inline guide::TopicStatus
    TopicStatusFromUno(css::guide::TopicStatus eStatus)
{
    return eStatus == css::guide::TopicStatus_DONE ? guide::TopicStatus::Done
                                                   : guide::TopicStatus::Draft;
}

inline css::guide::TopicStatus
    TopicStatusToUno(guide::TopicStatus eStatus)
{
    return eStatus == guide::TopicStatus::Done ? css::guide::TopicStatus_DONE
                                               : css::guide::TopicStatus_DRAFT;
}

inline OUString BlocksAsMarkdown(const css::uno::Reference<css::guide::XContent>& rContent)
{
    if (!rContent.is())
        return OUString();
    return BlocksToMarkdown(rContent->getBlocks());
}

inline void SnapshotProject(const css::uno::Reference<css::guide::XProject>& rProject,
                            guide::Project& rOut)
{
    if (SnapshotProjectNative(rProject, rOut))
        return;
    rOut.Reset();
    rOut.ClearTopics();
    rOut.Settings() = SettingsFromUno(rProject->getSettings());
    rOut.SetUrl(rProject->getUrl());

    const auto aTopics = rProject->getTopics();
    for (const auto& xTopic : aTopics)
    {
        if (!xTopic.is())
            continue;
        guide::Topic aTopic;
        aTopic.aId = xTopic->getId();
        aTopic.aTitle = xTopic->getTitle();
        aTopic.aParent = xTopic->getParentId();
        aTopic.aKeywords = xTopic->getKeywords();
        aTopic.aDescription = xTopic->getDescription();
        aTopic.eStatus = TopicStatusFromUno(xTopic->getStatus());
        aTopic.bExcluded = xTopic->isExcluded();
        aTopic.aContent = BlocksAsMarkdown(xTopic->getContent());
        rOut.Topics().push_back(std::move(aTopic));
    }

    const auto aSnippets = rProject->getSnippets();
    for (const auto& rSnippet : aSnippets)
    {
        guide::Snippet aTarget;
        aTarget.aId = rSnippet.Id;
        aTarget.aTitle = rSnippet.Name;
        aTarget.aContent = rSnippet.Content;
        rOut.Snippets().push_back(std::move(aTarget));
    }

    const auto aAssetNames = rProject->getAssetNames();
    for (const auto& rName : aAssetNames)
    {
        const auto aData = rProject->getAssetData(rName);
        if (aData.hasElements())
            rOut.Assets()[rName] = SequenceToBytes(aData);
    }
}

inline OUString LowercaseExtension(const OUString& rUrl)
{
    OUString aUrl = rUrl;
    const sal_Int32 nHash = aUrl.indexOf(u'#');
    if (nHash >= 0)
        aUrl = aUrl.copy(0, nHash);
    const sal_Int32 nQuery = aUrl.indexOf(u'?');
    if (nQuery >= 0)
        aUrl = aUrl.copy(0, nQuery);
    if (aUrl.endsWith(u"/"_ustr))
        return OUString();
    const sal_Int32 nSlash = aUrl.lastIndexOf(u'/');
    const OUString aTail = nSlash >= 0 ? aUrl.copy(nSlash + 1) : aUrl;
    const sal_Int32 nDot = aTail.lastIndexOf(u'.');
    if (nDot < 0)
        return OUString();
    return aTail.copy(nDot + 1).toAsciiLowerCase();
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
