/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideservices_common.hxx"
#include "guideservices_project.hxx"

#include "guideexport.hxx"

#include <com/sun/star/guide/XGuideFormat.hpp>
#include <com/sun/star/guide/XGuideFormatRegistry.hpp>
#include <com/sun/star/guide/XGuideProjectFactory.hpp>
#include <com/sun/star/guide/XGuideProjectListener.hpp>
#include <com/sun/star/guide/theFormatRegistry.hpp>
#include <com/sun/star/io/IOException.hpp>
#include <comphelper/processfactory.hxx>
#include <cppuhelper/implbase.hxx>
#include <com/sun/star/uno/XComponentContext.hpp>
#include <sal/log.hxx>

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>

using namespace css;
using namespace css::guide;
namespace nat = ::guide;

namespace guideservices
{
namespace
{
bool RunsEqual(const uno::Sequence<GuideRun>& rLeft, const uno::Sequence<GuideRun>& rRight)
{
    if (rLeft.getLength() != rRight.getLength())
        return false;
    for (sal_Int32 i = 0; i < rLeft.getLength(); ++i)
    {
        const GuideRun& a = rLeft[i];
        const GuideRun& b = rRight[i];
        if (a.Kind != b.Kind || a.Text != b.Text || a.Target != b.Target || a.Width != b.Width
            || a.Bold != b.Bold || a.Italic != b.Italic || a.Underline != b.Underline
            || a.Strikeout != b.Strikeout || a.Escapement != b.Escapement
            || a.FontFamily != b.FontFamily || a.FontSize != b.FontSize
            || a.TextColor != b.TextColor || a.BackgroundColor != b.BackgroundColor)
            return false;
    }
    return true;
}

bool BlocksEqual(const uno::Sequence<GuideBlock>& rLeft, const uno::Sequence<GuideBlock>& rRight)
{
    if (rLeft.getLength() != rRight.getLength())
        return false;
    for (sal_Int32 i = 0; i < rLeft.getLength(); ++i)
    {
        const GuideBlock& a = rLeft[i];
        const GuideBlock& b = rRight[i];
        if (a.Style != b.Style || a.List != b.List || a.ListLevel != b.ListLevel
            || a.Alignment != b.Alignment || a.IndentLeft != b.IndentLeft
            || a.IndentRight != b.IndentRight || a.IndentFirst != b.IndentFirst
            || a.SpaceAbove != b.SpaceAbove || a.SpaceBelow != b.SpaceBelow
            || a.LineSpacing != b.LineSpacing || a.Language != b.Language
            || !RunsEqual(a.Runs, b.Runs))
            return false;
    }
    return true;
}

void ThrowIoError(const OUString& rMessage)
{
    io::IOException aException;
    aException.Message = rMessage;
    throw aException;
}

class ContentImpl final : public cppu::WeakImplHelper<XGuideContent>
{
public:
    explicit ContentImpl(std::vector<GuideBlock> aBlocks)
        : m_aBlocks(std::move(aBlocks))
    {
    }

    explicit ContentImpl(const uno::Sequence<GuideBlock>& rBlocks)
        : m_aBlocks(BlocksFromSequence(rBlocks))
    {
    }

    uno::Sequence<GuideBlock> SAL_CALL getBlocks() override
    {
        return BlocksToSequence(m_aBlocks);
    }

    void SAL_CALL setBlocks(const uno::Sequence<GuideBlock>& rBlocks) override
    {
        m_aBlocks = BlocksFromSequence(rBlocks);
    }

    sal_Bool SAL_CALL equals(const uno::Reference<XGuideContent>& rOther) override
    {
        return rOther.is() && BlocksEqual(BlocksToSequence(m_aBlocks), rOther->getBlocks());
    }

    uno::Reference<XGuideContent> SAL_CALL clone() override
    {
        return new ContentImpl(m_aBlocks);
    }

private:
    std::vector<GuideBlock> m_aBlocks;
};

class ProjectImpl;

class TopicImpl final : public cppu::WeakImplHelper<XGuideTopic>
{
public:
    TopicImpl(uno::Reference<XGuideProject> xProject, OUString aId)
        : m_xProject(std::move(xProject))
        , m_aId(std::move(aId))
    {
    }

    OUString SAL_CALL getId() override { return m_aId; }
    OUString SAL_CALL getTitle() override;
    void SAL_CALL setTitle(const OUString& rTitle) override;
    OUString SAL_CALL getParentId() override;
    OUString SAL_CALL getKeywords() override;
    void SAL_CALL setKeywords(const OUString& rKeywords) override;
    OUString SAL_CALL getDescription() override;
    void SAL_CALL setDescription(const OUString& rDescription) override;
    TopicStatus SAL_CALL getStatus() override;
    void SAL_CALL setStatus(TopicStatus eStatus) override;
    sal_Bool SAL_CALL isExcluded() override;
    void SAL_CALL setExcluded(sal_Bool bExcluded) override;
    uno::Reference<XGuideContent> SAL_CALL getContent() override;
    void SAL_CALL setContent(const uno::Reference<XGuideContent>& rContent) override;

private:
    ProjectImpl* NativeProject() const;
    nat::GuideTopic* NativeTopic() const;

    uno::Reference<XGuideProject> m_xProject;
    OUString m_aId;
};

class TopicContentImpl final : public cppu::WeakImplHelper<XGuideContent>
{
public:
    TopicContentImpl(uno::Reference<XGuideProject> xProject, OUString aId)
        : m_xProject(std::move(xProject))
        , m_aId(std::move(aId))
    {
    }

    uno::Sequence<GuideBlock> SAL_CALL getBlocks() override;
    void SAL_CALL setBlocks(const uno::Sequence<GuideBlock>& rBlocks) override;
    sal_Bool SAL_CALL equals(const uno::Reference<XGuideContent>& rOther) override;
    uno::Reference<XGuideContent> SAL_CALL clone() override;

private:
    ProjectImpl* NativeProject() const;
    nat::GuideTopic* NativeTopic() const;

    uno::Reference<XGuideProject> m_xProject;
    OUString m_aId;
};

class ProjectImpl final : public cppu::WeakImplHelper<XGuideProject>
{
public:
    ProjectImpl() = default;

    nat::GuideTopic* FindNative(const OUString& rId) { return m_aProject.Find(rId); }

    void CopyFromNative(const nat::GuideProject& rProject)
    {
        m_aProject = rProject;
        m_aProject.SetModified(false);
    }

    void SetFormatId(const OUString& rFormatId) { msFormatId = rFormatId; }

    const nat::GuideProject& NativeProject() const { return m_aProject; }

    void MarkModified()
    {
        if (!m_aProject.IsModified())
        {
            m_aProject.SetModified(true);
            NotifyProjectChanged();
        }
    }

    void NotifyTopicListChanged()
    {
        auto aListeners = m_aListeners;
        for (const auto& xListener : aListeners)
        {
            try { xListener->topicListChanged(); }
            catch (...) {}
        }
    }

    void NotifyTopicChanged(const OUString& rId)
    {
        auto aListeners = m_aListeners;
        for (const auto& xListener : aListeners)
        {
            try { xListener->topicChanged(rId); }
            catch (...) {}
        }
    }

    void NotifyTopicTitleChanged(const OUString& rId, const OUString& rTitle)
    {
        auto aListeners = m_aListeners;
        for (const auto& xListener : aListeners)
        {
            try { xListener->topicTitleChanged(rId, rTitle); }
            catch (...) {}
        }
    }

    void NotifyProjectChanged()
    {
        auto aListeners = m_aListeners;
        for (const auto& xListener : aListeners)
        {
            try { xListener->projectChanged(); }
            catch (...) {}
        }
    }

    void NotifyProjectSaved(const OUString& rUrl)
    {
        auto aListeners = m_aListeners;
        for (const auto& xListener : aListeners)
        {
            try { xListener->projectSaved(rUrl); }
            catch (...) {}
        }
    }

    void LoadNative(const OUString& rUrl)
    {
        OUString aError;
        if (!m_aProject.Load(rUrl, aError))
            ThrowIoError(aError.isEmpty() ? u"Cannot open the project"_ustr : aError);
        m_aProject.SetModified(false);
    }

    void SaveNative(const OUString& rUrl)
    {
        OUString aError;
        if (!m_aProject.Save(rUrl, aError))
            ThrowIoError(aError.isEmpty() ? u"Cannot save the project"_ustr : aError);
    }

    uno::Reference<XGuideProject> Self()
    {
        return uno::Reference<XGuideProject>(static_cast<XGuideProject*>(this));
    }

    OUString SAL_CALL getUrl() override { return m_aProject.Url(); }
    OUString SAL_CALL getFormatId() override { return msFormatId; }
    OUString SAL_CALL getTitle() override { return m_aProject.ProjectTitle(); }
    sal_Bool SAL_CALL isModified() override { return m_aProject.IsModified(); }

    void SAL_CALL setModified(sal_Bool bModified) override
    {
        const bool bBefore = m_aProject.IsModified();
        m_aProject.SetModified(bModified);
        if (bBefore != static_cast<bool>(bModified))
            NotifyProjectChanged();
    }

    GuideProjectSettings SAL_CALL getSettings() override
    {
        return SettingsToUno(m_aProject.Settings());
    }

    void SAL_CALL setSettings(const GuideProjectSettings& rSettings) override
    {
        m_aProject.Settings() = SettingsFromUno(rSettings);
        MarkModified();
        NotifyProjectChanged();
    }

    uno::Sequence<uno::Reference<XGuideTopic>> SAL_CALL getTopics() override
    {
        std::vector<uno::Reference<XGuideTopic>> aTopics;
        aTopics.reserve(m_aProject.Topics().size());
        for (const nat::GuideTopic& rTopic : m_aProject.Topics())
            aTopics.push_back(new TopicImpl(Self(), rTopic.aId));
        return uno::Sequence<uno::Reference<XGuideTopic>>(
            aTopics.data(), static_cast<sal_Int32>(aTopics.size()));
    }

    uno::Reference<XGuideTopic> SAL_CALL getTopic(const OUString& rId) override
    {
        if (!m_aProject.Find(rId))
            return {};
        return new TopicImpl(Self(), rId);
    }

    uno::Reference<XGuideTopic> SAL_CALL createTopic(const OUString& rTitle,
                                                     const OUString& rParentId,
                                                     const uno::Sequence<GuideBlock>& rContent) override
    {
        nat::GuideTopic aTopic;
        aTopic.aId = m_aProject.NewId();
        aTopic.aTitle = rTitle;
        if (!rParentId.isEmpty() && m_aProject.Find(rParentId))
            aTopic.aParent = rParentId;
        aTopic.aContent = BlocksToMarkdown(rContent);
        m_aProject.Topics().push_back(std::move(aTopic));
        const OUString aId = m_aProject.Topics().back().aId;
        MarkModified();
        NotifyTopicListChanged();
        NotifyProjectChanged();
        return new TopicImpl(Self(), aId);
    }

    OUString SAL_CALL duplicateTopic(const OUString& rTopicId) override
    {
        const OUString aNewId = m_aProject.DuplicateTopic(rTopicId);
        if (!aNewId.isEmpty())
        {
            MarkModified();
            NotifyTopicListChanged();
            NotifyProjectChanged();
        }
        return aNewId;
    }

    sal_Bool SAL_CALL removeTopic(const OUString& rTopicId) override
    {
        if (!m_aProject.Find(rTopicId))
            return false;
        m_aProject.RemoveWithChildren(rTopicId);
        MarkModified();
        NotifyTopicListChanged();
        NotifyProjectChanged();
        return true;
    }

    sal_Bool SAL_CALL renameTopicId(const OUString& rOldId, const OUString& rNewId) override
    {
        if (!m_aProject.Find(rOldId))
            return false;
        if (rOldId == rNewId)
            return true;
        OUString aError;
        if (!m_aProject.RenameTopicId(rOldId, rNewId, aError))
            return false;
        MarkModified();
        NotifyTopicListChanged();
        NotifyTopicChanged(rNewId);
        NotifyProjectChanged();
        return true;
    }

    sal_Bool SAL_CALL moveTopic(const OUString& rTopicId, const OUString& rParentId) override
    {
        if (!m_aProject.MoveTopicTo(rTopicId, rParentId, -1))
            return false;
        MarkModified();
        NotifyTopicListChanged();
        NotifyProjectChanged();
        return true;
    }

    sal_Bool SAL_CALL canMoveTopic(const OUString& rTopicId, const OUString& rParentId) override
    {
        if (!m_aProject.Find(rTopicId))
            return false;
        if (rParentId.isEmpty())
            return true;
        return m_aProject.CanMoveTopicRelative(rTopicId, rParentId, true, false);
    }

    sal_Bool SAL_CALL moveTopicUp(const OUString& rTopicId) override
    {
        if (!m_aProject.MoveTopicUp(rTopicId))
            return false;
        MarkModified();
        NotifyTopicListChanged();
        NotifyProjectChanged();
        return true;
    }

    sal_Bool SAL_CALL moveTopicDown(const OUString& rTopicId) override
    {
        if (!m_aProject.MoveTopicDown(rTopicId))
            return false;
        MarkModified();
        NotifyTopicListChanged();
        NotifyProjectChanged();
        return true;
    }

    sal_Bool SAL_CALL promoteTopic(const OUString& rTopicId) override
    {
        if (!m_aProject.PromoteTopic(rTopicId))
            return false;
        MarkModified();
        NotifyTopicListChanged();
        NotifyProjectChanged();
        return true;
    }

    sal_Bool SAL_CALL demoteTopic(const OUString& rTopicId) override
    {
        if (!m_aProject.DemoteTopic(rTopicId))
            return false;
        MarkModified();
        NotifyTopicListChanged();
        NotifyProjectChanged();
        return true;
    }

    sal_Bool SAL_CALL canMoveTopicRelative(const OUString& rTopicId, const OUString& rTargetId,
                                           sal_Bool bInto, sal_Bool bAfter) override
    {
        return m_aProject.CanMoveTopicRelative(rTopicId, rTargetId, bInto, bAfter);
    }

    sal_Bool SAL_CALL moveTopicRelative(const OUString& rTopicId, const OUString& rTargetId,
                                        sal_Bool bInto, sal_Bool bAfter) override
    {
        if (!m_aProject.MoveTopicRelative(rTopicId, rTargetId, bInto, bAfter))
            return false;
        MarkModified();
        NotifyTopicListChanged();
        NotifyProjectChanged();
        return true;
    }

    uno::Sequence<OUString> SAL_CALL getTopicPath(const OUString& rTopicId) override
    {
        std::vector<OUString> aParts;
        const nat::GuideTopic* pCurrent = m_aProject.Find(rTopicId);
        std::set<const nat::GuideTopic*> aSeen;
        while (pCurrent && aSeen.insert(pCurrent).second)
        {
            aParts.push_back(pCurrent->aTitle);
            if (pCurrent->aParent.isEmpty())
                break;
            pCurrent = m_aProject.Find(pCurrent->aParent);
        }
        std::reverse(aParts.begin(), aParts.end());
        return uno::Sequence<OUString>(aParts.data(), static_cast<sal_Int32>(aParts.size()));
    }

    uno::Sequence<OUString> SAL_CALL getDefaultExportTopicIds() override
    {
        const std::vector<OUString> aIds = nat::DefaultExportSelection(m_aProject);
        return uno::Sequence<OUString>(aIds.data(), static_cast<sal_Int32>(aIds.size()));
    }

    uno::Sequence<GuideSnippet> SAL_CALL getSnippets() override
    {
        const auto& rSnippets = m_aProject.Snippets();
        uno::Sequence<GuideSnippet> aResult(static_cast<sal_Int32>(rSnippets.size()));
        GuideSnippet* pResult = aResult.getArray();
        for (sal_Int32 i = 0; i < aResult.getLength(); ++i)
        {
            pResult[i].Id = rSnippets[static_cast<size_t>(i)].aId;
            pResult[i].Name = rSnippets[static_cast<size_t>(i)].aTitle;
            pResult[i].Content = rSnippets[static_cast<size_t>(i)].aContent;
        }
        return aResult;
    }

    GuideSnippet SAL_CALL addSnippet(const OUString& rName, const OUString& rContent) override
    {
        const nat::GuideSnippet& rSnippet = m_aProject.AddSnippet(rName, rContent);
        GuideSnippet aResult;
        aResult.Id = rSnippet.aId;
        aResult.Name = rSnippet.aTitle;
        aResult.Content = rSnippet.aContent;
        MarkModified();
        NotifyProjectChanged();
        return aResult;
    }

    void SAL_CALL removeSnippet(const OUString& rId) override
    {
        m_aProject.RemoveSnippet(rId);
        MarkModified();
        NotifyProjectChanged();
    }

    uno::Sequence<OUString> SAL_CALL getAssetNames() override
    {
        std::vector<OUString> aNames;
        aNames.reserve(m_aProject.Assets().size());
        for (const auto& [rName, rData] : m_aProject.Assets())
            aNames.push_back(rName);
        return uno::Sequence<OUString>(aNames.data(), static_cast<sal_Int32>(aNames.size()));
    }

    uno::Sequence<sal_Int8> SAL_CALL getAssetData(const OUString& rName) override
    {
        const OString* pData = m_aProject.FindAsset(rName);
        return pData ? BytesToSequence(*pData) : uno::Sequence<sal_Int8>();
    }

    OUString SAL_CALL addAsset(const uno::Sequence<sal_Int8>& rData,
                               const OUString& rSuggestedName) override
    {
        const OUString aPath = m_aProject.AddAsset(SequenceToBytes(rData), rSuggestedName);
        if (!aPath.isEmpty())
        {
            MarkModified();
            NotifyProjectChanged();
        }
        return aPath;
    }

    void SAL_CALL loadFromURL(const OUString& rUrl) override
    {
        const uno::Reference<XGuideFormatRegistry> xRegistry
            = theFormatRegistry::get(comphelper::getProcessComponentContext());
        uno::Reference<XGuideFormat> xFormat;
        if (xRegistry.is())
            xFormat = xRegistry->findFormat(rUrl, false);
        if (!xFormat.is())
            ThrowIoError(u"Unsupported project format"_ustr);
        const uno::Reference<XGuideProject> xLoaded = xFormat->readProject(rUrl);
        if (!xLoaded.is())
            ThrowIoError(u"Cannot open the project"_ustr);
        if (auto* pNative = dynamic_cast<ProjectImpl*>(xLoaded.get()))
            m_aProject = pNative->m_aProject;
        else
            CopyFromInterface(xLoaded);
        m_aProject.SetUrl(rUrl);
        m_aProject.SetModified(false);
        msFormatId = xFormat->getId();
        NotifyTopicListChanged();
        NotifyProjectChanged();
    }

    void SAL_CALL store() override
    {
        const OUString aUrl = m_aProject.Url();
        if (aUrl.isEmpty())
            ThrowIoError(u"The project has no file location"_ustr);
        storeToURL(aUrl);
    }

    void SAL_CALL storeToURL(const OUString& rUrl) override
    {
        const uno::Reference<XGuideFormatRegistry> xRegistry
            = theFormatRegistry::get(comphelper::getProcessComponentContext());
        uno::Reference<XGuideFormat> xFormat;
        if (xRegistry.is())
            xFormat = xRegistry->findFormat(rUrl, true);
        if (!xFormat.is())
            ThrowIoError(u"Cannot find a writer for the project format"_ustr);
        xFormat->writeProject(Self(), rUrl);
        m_aProject.SetUrl(rUrl);
        m_aProject.SetModified(false);
        msFormatId = xFormat->getId();
        NotifyProjectSaved(rUrl);
        NotifyProjectChanged();
    }

    void SAL_CALL addListener(const uno::Reference<XGuideProjectListener>& xListener) override
    {
        if (!xListener.is())
            return;
        for (const auto& xExisting : m_aListeners)
            if (xExisting.get() == xListener.get())
                return;
        m_aListeners.push_back(xListener);
    }

    void SAL_CALL removeListener(const uno::Reference<XGuideProjectListener>& xListener) override
    {
        m_aListeners.erase(
            std::remove_if(m_aListeners.begin(), m_aListeners.end(),
                           [&](const uno::Reference<XGuideProjectListener>& xExisting)
                           { return xExisting.get() == xListener.get(); }),
            m_aListeners.end());
    }

private:
    void CopyFromInterface(const uno::Reference<XGuideProject>& rSource)
    {
        m_aProject.Reset();
        m_aProject.ClearTopics();
        m_aProject.Settings() = SettingsFromUno(rSource->getSettings());
        m_aProject.SetUrl(rSource->getUrl());
        const auto aTopics = rSource->getTopics();
        for (const auto& xTopic : aTopics)
        {
            if (!xTopic.is())
                continue;
            nat::GuideTopic aTopic;
            aTopic.aId = xTopic->getId();
            aTopic.aTitle = xTopic->getTitle();
            aTopic.aParent = xTopic->getParentId();
            aTopic.aKeywords = xTopic->getKeywords();
            aTopic.aDescription = xTopic->getDescription();
            aTopic.eStatus = TopicStatusFromUno(xTopic->getStatus());
            aTopic.bExcluded = xTopic->isExcluded();
            aTopic.aContent = BlocksAsMarkdown(xTopic->getContent());
            m_aProject.Topics().push_back(std::move(aTopic));
        }
        const auto aSnippets = rSource->getSnippets();
        for (const auto& rSnippet : aSnippets)
        {
            nat::GuideSnippet aTarget;
            aTarget.aId = rSnippet.Id;
            aTarget.aTitle = rSnippet.Name;
            aTarget.aContent = rSnippet.Content;
            m_aProject.Snippets().push_back(std::move(aTarget));
        }
        const auto aAssetNames = rSource->getAssetNames();
        for (const auto& rName : aAssetNames)
        {
            const auto aData = rSource->getAssetData(rName);
            if (aData.hasElements())
                m_aProject.Assets()[rName] = SequenceToBytes(aData);
        }
    }

    nat::GuideProject m_aProject;
    OUString msFormatId = u"guide-v4"_ustr;
    std::vector<uno::Reference<XGuideProjectListener>> m_aListeners;
};

ProjectImpl* TopicImpl::NativeProject() const
{
    return dynamic_cast<ProjectImpl*>(m_xProject.get());
}

nat::GuideTopic* TopicImpl::NativeTopic() const
{
    ProjectImpl* pProject = NativeProject();
    return pProject ? pProject->FindNative(m_aId) : nullptr;
}

OUString SAL_CALL TopicImpl::getTitle()
{
    const nat::GuideTopic* pTopic = NativeTopic();
    return pTopic ? pTopic->aTitle : OUString();
}

void SAL_CALL TopicImpl::setTitle(const OUString& rTitle)
{
    nat::GuideTopic* pTopic = NativeTopic();
    if (!pTopic || pTopic->aTitle == rTitle)
        return;
    pTopic->aTitle = rTitle;
    if (ProjectImpl* pProject = NativeProject())
    {
        pProject->MarkModified();
        pProject->NotifyTopicTitleChanged(m_aId, rTitle);
        pProject->NotifyTopicChanged(m_aId);
        pProject->NotifyProjectChanged();
    }
}

OUString SAL_CALL TopicImpl::getParentId()
{
    const nat::GuideTopic* pTopic = NativeTopic();
    return pTopic ? pTopic->aParent : OUString();
}

OUString SAL_CALL TopicImpl::getKeywords()
{
    const nat::GuideTopic* pTopic = NativeTopic();
    return pTopic ? pTopic->aKeywords : OUString();
}

void SAL_CALL TopicImpl::setKeywords(const OUString& rKeywords)
{
    nat::GuideTopic* pTopic = NativeTopic();
    if (!pTopic || pTopic->aKeywords == rKeywords)
        return;
    pTopic->aKeywords = rKeywords;
    if (ProjectImpl* pProject = NativeProject())
    {
        pProject->MarkModified();
        pProject->NotifyTopicChanged(m_aId);
        pProject->NotifyProjectChanged();
    }
}

OUString SAL_CALL TopicImpl::getDescription()
{
    const nat::GuideTopic* pTopic = NativeTopic();
    return pTopic ? pTopic->aDescription : OUString();
}

void SAL_CALL TopicImpl::setDescription(const OUString& rDescription)
{
    nat::GuideTopic* pTopic = NativeTopic();
    if (!pTopic || pTopic->aDescription == rDescription)
        return;
    pTopic->aDescription = rDescription;
    if (ProjectImpl* pProject = NativeProject())
    {
        pProject->MarkModified();
        pProject->NotifyTopicChanged(m_aId);
        pProject->NotifyProjectChanged();
    }
}

TopicStatus SAL_CALL TopicImpl::getStatus()
{
    const nat::GuideTopic* pTopic = NativeTopic();
    return TopicStatusToUno(pTopic ? pTopic->eStatus : nat::TopicStatus::Draft);
}

void SAL_CALL TopicImpl::setStatus(TopicStatus eStatus)
{
    nat::GuideTopic* pTopic = NativeTopic();
    if (!pTopic)
        return;
    const nat::TopicStatus eNative = TopicStatusFromUno(eStatus);
    if (pTopic->eStatus == eNative)
        return;
    pTopic->eStatus = eNative;
    if (ProjectImpl* pProject = NativeProject())
    {
        pProject->MarkModified();
        pProject->NotifyTopicChanged(m_aId);
        pProject->NotifyProjectChanged();
    }
}

sal_Bool SAL_CALL TopicImpl::isExcluded()
{
    const nat::GuideTopic* pTopic = NativeTopic();
    return pTopic && pTopic->bExcluded;
}

void SAL_CALL TopicImpl::setExcluded(sal_Bool bExcluded)
{
    nat::GuideTopic* pTopic = NativeTopic();
    if (!pTopic || pTopic->bExcluded == static_cast<bool>(bExcluded))
        return;
    pTopic->bExcluded = bExcluded;
    if (ProjectImpl* pProject = NativeProject())
    {
        pProject->MarkModified();
        pProject->NotifyTopicChanged(m_aId);
        pProject->NotifyProjectChanged();
    }
}

uno::Reference<XGuideContent> SAL_CALL TopicImpl::getContent()
{
    return new TopicContentImpl(m_xProject, m_aId);
}

void SAL_CALL TopicImpl::setContent(const uno::Reference<XGuideContent>& rContent)
{
    nat::GuideTopic* pTopic = NativeTopic();
    if (!pTopic)
        return;
    const OUString aMarkdown = BlocksAsMarkdown(rContent);
    if (pTopic->aContent == aMarkdown)
        return;
    pTopic->aContent = aMarkdown;
    if (ProjectImpl* pProject = NativeProject())
    {
        pProject->MarkModified();
        pProject->NotifyTopicChanged(m_aId);
        pProject->NotifyProjectChanged();
    }
}

ProjectImpl* TopicContentImpl::NativeProject() const
{
    return dynamic_cast<ProjectImpl*>(m_xProject.get());
}

nat::GuideTopic* TopicContentImpl::NativeTopic() const
{
    ProjectImpl* pProject = NativeProject();
    return pProject ? pProject->FindNative(m_aId) : nullptr;
}

uno::Sequence<GuideBlock> SAL_CALL TopicContentImpl::getBlocks()
{
    const nat::GuideTopic* pTopic = NativeTopic();
    if (!pTopic)
        return {};
    return MarkdownToBlocks(pTopic->aContent);
}

void SAL_CALL TopicContentImpl::setBlocks(const uno::Sequence<GuideBlock>& rBlocks)
{
    nat::GuideTopic* pTopic = NativeTopic();
    if (!pTopic)
        return;
    const OUString aMarkdown = BlocksToMarkdown(rBlocks);
    if (pTopic->aContent == aMarkdown)
        return;
    pTopic->aContent = aMarkdown;
    if (ProjectImpl* pProject = NativeProject())
    {
        pProject->MarkModified();
        pProject->NotifyTopicChanged(m_aId);
        pProject->NotifyProjectChanged();
    }
}

sal_Bool SAL_CALL TopicContentImpl::equals(const uno::Reference<XGuideContent>& rOther)
{
    return rOther.is() && BlocksEqual(getBlocks(), rOther->getBlocks());
}

uno::Reference<XGuideContent> SAL_CALL TopicContentImpl::clone()
{
    return new ContentImpl(getBlocks());
}

class ProjectFactoryImpl final : public cppu::WeakImplHelper<XGuideProjectFactory>
{
public:
    uno::Reference<XGuideProject> SAL_CALL createProject() override
    {
        return new ProjectImpl();
    }

    uno::Reference<XGuideContent> SAL_CALL createContent(
        const uno::Sequence<GuideBlock>& rBlocks) override
    {
        return new ContentImpl(rBlocks);
    }
};

class FormatV4Impl final : public cppu::WeakImplHelper<XGuideFormat>
{
public:
    OUString SAL_CALL getId() override { return u"guide-v4"_ustr; }
    OUString SAL_CALL getDisplayName() override { return u"LibreStudio Guide project"_ustr; }
    uno::Sequence<OUString> SAL_CALL getFileExtensions() override
    {
        return { u"lsguide"_ustr };
    }
    sal_Int32 SAL_CALL getPriority() override { return 0; }
    sal_Bool SAL_CALL canRead(const OUString&) override { return true; }
    sal_Bool SAL_CALL canWrite(const OUString&) override { return true; }

    uno::Reference<XGuideProject> SAL_CALL readProject(const OUString& rUrl) override
    {
        ProjectImpl* pProject = new ProjectImpl();
        uno::Reference<XGuideProject> xProject(static_cast<XGuideProject*>(pProject));
        pProject->LoadNative(rUrl);
        return xProject;
    }

    void SAL_CALL writeProject(const uno::Reference<XGuideProject>& xProject,
                               const OUString& rUrl) override
    {
        if (!xProject.is())
            ThrowIoError(u"Cannot save the project"_ustr);
        if (auto* pProject = dynamic_cast<ProjectImpl*>(xProject.get()))
            pProject->SaveNative(rUrl);
        else
        {
            nat::GuideProject aProject;
            SnapshotProject(xProject, aProject);
            OUString aError;
            if (!aProject.Save(rUrl, aError))
                ThrowIoError(aError);
        }
    }
};

class FormatRegistryImpl final : public cppu::WeakImplHelper<XGuideFormatRegistry>
{
public:
    FormatRegistryImpl()
    {
        registerFormat(uno::Reference<XGuideFormat>(new FormatV4Impl()));
        registerFormat(CreateLibreOfficeHelpFormat());
    }

    void SAL_CALL registerFormat(const uno::Reference<XGuideFormat>& xFormat) override
    {
        if (!xFormat.is())
            return;
        const OUString aId = xFormat->getId();
        for (auto& xExisting : m_aFormats)
        {
            if (xExisting->getId() == aId)
            {
                xExisting = xFormat;
                return;
            }
        }
        m_aFormats.push_back(xFormat);
    }

    void SAL_CALL unregisterFormat(const OUString& rFormatId) override
    {
        m_aFormats.erase(
            std::remove_if(m_aFormats.begin(), m_aFormats.end(),
                           [&](const uno::Reference<XGuideFormat>& xFormat)
                           { return xFormat->getId() == rFormatId; }),
            m_aFormats.end());
    }

    uno::Sequence<uno::Reference<XGuideFormat>> SAL_CALL getFormats() override
    {
        return uno::Sequence<uno::Reference<XGuideFormat>>(
            m_aFormats.data(), static_cast<sal_Int32>(m_aFormats.size()));
    }

    uno::Reference<XGuideFormat> SAL_CALL getFormat(const OUString& rFormatId) override
    {
        for (const auto& xFormat : m_aFormats)
            if (xFormat->getId() == rFormatId)
                return xFormat;
        return {};
    }

    uno::Reference<XGuideFormat> SAL_CALL findFormat(const OUString& rUrl,
                                                     sal_Bool bForWriting) override
    {
        const OUString aExt = LowercaseExtension(rUrl);
        uno::Reference<XGuideFormat> xBest;
        sal_Int32 nBestPriority = 0;
        bool bHaveBest = false;
        auto consider = [&](const uno::Reference<XGuideFormat>& xFormat)
        {
            const sal_Int32 nPriority = xFormat->getPriority();
            if (!bHaveBest || nPriority >= nBestPriority)
            {
                xBest = xFormat;
                nBestPriority = nPriority;
                bHaveBest = true;
            }
        };
        bool bExplicitOwner = false;
        if (!aExt.isEmpty())
        {
            for (const auto& xFormat : m_aFormats)
            {
                try
                {
                    const auto aExtensions = xFormat->getFileExtensions();
                    bool bMatch = false;
                    for (const auto& rExt : aExtensions)
                    {
                        if (rExt.toAsciiLowerCase() == aExt)
                        {
                            bMatch = true;
                            break;
                        }
                    }
                    if (bMatch)
                    {
                        bExplicitOwner = true;
                        if (bForWriting ? xFormat->canWrite(rUrl) : xFormat->canRead(rUrl))
                            consider(xFormat);
                    }
                }
                catch (const uno::Exception&)
                {
                }
            }
        }
        if (xBest.is())
            return xBest;
        if (bForWriting && bExplicitOwner)
            return {};
        for (const auto& xFormat : m_aFormats)
        {
            try
            {
                if (bForWriting ? xFormat->canWrite(rUrl) : xFormat->canRead(rUrl))
                    consider(xFormat);
            }
            catch (const uno::Exception&)
            {
            }
        }
        return xBest;
    }

private:
    std::vector<uno::Reference<XGuideFormat>> m_aFormats;
};
}

uno::Reference<XGuideProject> CreateProjectFromNative(nat::GuideProject&& rProject,
                                                      const OUString& rFormatId)
{
    ProjectImpl* pProject = new ProjectImpl();
    uno::Reference<XGuideProject> xProject(static_cast<XGuideProject*>(pProject));
    pProject->CopyFromNative(rProject);
    pProject->SetFormatId(rFormatId);
    return xProject;
}

bool SnapshotProjectNative(const uno::Reference<XGuideProject>& rProject,
                           nat::GuideProject& rOut)
{
    if (auto* pProject = dynamic_cast<ProjectImpl*>(rProject.get()))
    {
        rOut = pProject->NativeProject();
        return true;
    }
    return false;
}

} // namespace guideservices

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_Project_get_implementation(css::uno::XComponentContext*,
                                                   css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::ProjectImpl());
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_ProjectFactory_get_implementation(css::uno::XComponentContext*,
                                                          css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::ProjectFactoryImpl());
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_FormatV4_get_implementation(css::uno::XComponentContext*,
                                                    css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::FormatV4Impl());
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_FormatRegistry_get_implementation(css::uno::XComponentContext*,
                                                          css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::FormatRegistryImpl());
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
