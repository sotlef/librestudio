/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guidepanel.hxx"

#include "guidecontent.hxx"
#include "guideeditor.hxx"
#include "guideviewshell.hxx"

#include <com/sun/star/guide/GuideTopicTemplate.hpp>
#include <com/sun/star/guide/XGuideContent.hpp>
#include <com/sun/star/guide/XGuideExportRegistry.hpp>
#include <com/sun/star/guide/XGuideExporter.hpp>
#include <com/sun/star/guide/XGuideFormat.hpp>
#include <com/sun/star/guide/XGuideFormatRegistry.hpp>
#include <com/sun/star/guide/XGuideImportRegistry.hpp>
#include <com/sun/star/guide/XGuideImporter.hpp>
#include <com/sun/star/guide/XGuidePluginRegistry.hpp>
#include <com/sun/star/guide/XGuidePrinter.hpp>
#include <com/sun/star/guide/XGuideTemplateEngine.hpp>
#include <com/sun/star/guide/XGuideTopic.hpp>
#include <com/sun/star/guide/theExportRegistry.hpp>
#include <com/sun/star/guide/theFormatRegistry.hpp>
#include <com/sun/star/guide/theImportRegistry.hpp>
#include <com/sun/star/guide/thePluginRegistry.hpp>
#include <com/sun/star/guide/thePrinter.hpp>
#include <com/sun/star/guide/theProjectFactory.hpp>
#include <com/sun/star/guide/theTemplateEngine.hpp>
#include <comphelper/processfactory.hxx>
#include <osl/detail/file.h>
#include <osl/file.hxx>
#include <rtl/strbuf.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>
#include <vcl/svapp.hxx>
#include <vcl/weld/DrawingArea.hxx>
#include <vcl/weld/ScrolledWindow.hxx>
#include <vcl/weld/Widget.hxx>

#include <algorithm>
#include <cstring>
#include <set>

namespace guide
{
namespace
{
using css::guide::GuideBlock;

bool IsValidTopicIdUi(const OUString& rId)
{
    if (rId.isEmpty() || rId.getLength() > 128)
        return false;
    for (sal_Int32 i = 0; i < rId.getLength(); ++i)
    {
        const sal_Unicode c = rId[i];
        const bool bOk = (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z')
                         || (c >= u'0' && c <= u'9') || c == u'-' || c == u'_';
        if (!bOk)
            return false;
    }
    return true;
}

std::vector<GuideBlock> BlocksFromSeq(const css::uno::Sequence<GuideBlock>& rBlocks)
{
    return std::vector<GuideBlock>(rBlocks.begin(), rBlocks.end());
}

css::uno::Sequence<GuideBlock> BlocksToSeq(const std::vector<GuideBlock>& rBlocks)
{
    return css::uno::Sequence<GuideBlock>(rBlocks.data(),
                                           static_cast<sal_Int32>(rBlocks.size()));
}

OUString SeqBlocksToMarkdown(const css::uno::Sequence<GuideBlock>& rBlocks)
{
    return content::SerializeMarkdown(content::FromBlocks(BlocksFromSeq(rBlocks)));
}

css::uno::Sequence<sal_Int8> BytesToSeq(const OString& rData)
{
    const sal_Int32 nLen = rData.getLength();
    css::uno::Sequence<sal_Int8> aResult(nLen);
    if (nLen > 0)
        std::memcpy(aResult.getArray(), rData.getStr(), static_cast<size_t>(nLen));
    return aResult;
}

OString SeqToBytes(const css::uno::Sequence<sal_Int8>& rData)
{
    if (!rData.hasElements())
        return OString();
    return OString(reinterpret_cast<const char*>(rData.getConstArray()), rData.getLength());
}

}

GuidePanel::GuidePanel(vcl::Window* pParent)
    : InterimItemWindow(pParent, u"guide/ui/guidepanel.ui"_ustr, u"GuidePanelRoot"_ustr)
    , m_xTitle(m_xBuilder->weld_entry(u"topic_title"_ustr))
    , m_xEditorScroll(m_xBuilder->weld_scrolled_window(u"editor_scroll"_ustr, true))
{
    m_xEditor = std::make_unique<GuideEditView>();
    m_xEditWeld = std::make_unique<weld::CustomWeld>(*m_xBuilder, u"editview"_ustr, *m_xEditor);
    m_xEditor->SetModifyHdl(LINK(this, GuidePanel, EditorModifiedHdl));
    m_xEditor->SetChangeHdl([this]
                            {
                                if (!m_bSyncing)
                                    NotifyFormatChanged();
                            });
    m_xEditor->SetFindKeyHdl([this](bool bBackward)
                             {
                                 if (m_aFindState.aFindWhat.isEmpty())
                                     Say(u"Type what to find"_ustr);
                                 else if (FindNext(bBackward))
                                     Say(OUString());
                                 else
                                     Say(u"No matches found"_ustr);
                             });
    m_xEditor->SetAssetProvider([this](const OUString& rPath) -> OString
                                {
                                    if (!m_xProject.is())
                                        return OString();
                                    return SeqToBytes(m_xProject->getAssetData(rPath));
                                });
    m_xEditor->SetLinkActivateHdl([this](const OUString& rTarget)
                                  { ActivateLink(rTarget); });
    m_xEditor->SetLinkTooltipHdl([this](const OUString& rTarget)
                                 { return LinkTooltip(rTarget); });
    m_xEditor->SetContextMenuHdl([this](const tools::Rectangle& rArea)
                                 {
                                     Shell* pShell = Shell::Current();
                                     weld::DrawingArea* pArea
                                         = m_xEditor ? m_xEditor->GetDrawingArea() : nullptr;
                                     if (pShell && pArea)
                                         pShell->ShowEditorContextMenu(*pArea, rArea);
                                 });
    m_xEditor->SetScrollChangeHdl([this] { UpdateEditorScrollBar(); });
    if (m_xEditorScroll)
        m_xEditorScroll->connect_vadjustment_value_changed(
            LINK(this, GuidePanel, EditorScrollHdl));

    if (m_xTitle)
        m_xTitle->connect_changed(LINK(this, GuidePanel, TitleChangedHdl));

    m_xProjectFactory = css::guide::theProjectFactory::get(
        comphelper::getProcessComponentContext());
    try
    {
        css::guide::thePluginRegistry::get(comphelper::getProcessComponentContext())
            ->activatePlugins();
    }
    catch (const css::uno::Exception& rException)
    {
        SAL_WARN("guide", "cannot activate plugins: " << rException.Message);
    }
    m_xProject = m_xProjectFactory->createProject();
    InvalidateCache();
    if (HasTopics())
        ShowTopic(m_aUiTopics.front().aId);
    UpdateEditorScrollBar();
    m_aAutosaveTimer.SetInvokeHandler(LINK(this, GuidePanel, AutosaveHdl));
    m_aAutosaveTimer.SetTimeout(30000);
    m_aAutosaveTimer.Start();
}

GuidePanel::~GuidePanel() { disposeOnce(); }

void GuidePanel::dispose()
{
    m_aAutosaveTimer.Stop();
    if (m_xEditor)
    {
        m_xEditor->SetChangeHdl(nullptr);
        m_xEditor->SetFindKeyHdl(nullptr);
        m_xEditor->SetScrollChangeHdl(nullptr);
        m_xEditor->SetLinkTooltipHdl(nullptr);
        m_xEditor->SetContextMenuHdl(nullptr);
    }
    m_xEditorScroll.reset();
    m_xEditWeld.reset();
    m_xEditor.reset();
    mpTopicListListener = nullptr;
    m_xTitle.reset();
    InterimItemWindow::dispose();
}

void GuidePanel::Say(const OUString& rMessage) const
{
    if (m_aMessageHdl)
        m_aMessageHdl(rMessage);
}

void GuidePanel::NotifyChanged()
{
    if (m_aChangedHdl)
        m_aChangedHdl();
}

void GuidePanel::NotifyFormatChanged()
{
    if (m_aFormatChangedHdl)
        m_aFormatChangedHdl();
}

GuideEditView& GuidePanel::Editor()
{
    return *m_xEditor;
}

OUString GuidePanel::SelectedText() const
{
    return m_xEditor ? m_xEditor->SelectedText() : OUString();
}

bool GuidePanel::FindNext(bool bBackward)
{
    if (!m_xEditor || m_aFindState.aFindWhat.isEmpty())
        return false;
    FindOptions aOptions;
    aOptions.bMatchCase = m_aFindState.bMatchCase;
    aOptions.bWholeWords = m_aFindState.bWholeWords;
    return m_xEditor->Find(m_aFindState.aFindWhat, bBackward, aOptions);
}


void GuidePanel::EnsureCache() const
{
    if (m_bCacheValid || !m_xProject.is())
        return;
    m_aUiUrl = m_xProject->getUrl();
    m_aUiTitle = m_xProject->getTitle();
    const css::guide::GuideProjectSettings aUnoSettings = m_xProject->getSettings();
    m_aUiSettings.aTitle = aUnoSettings.Title;
    m_aUiSettings.aVersion = aUnoSettings.Version;
    m_aUiSettings.aAuthor = aUnoSettings.Author;
    m_aUiSettings.aLanguage = aUnoSettings.Language;
    m_aUiSettings.aStartTopic = aUnoSettings.StartTopic;
    m_aUiSettings.aTemplate = aUnoSettings.Template;
    m_aUiSettings.aCustomCss = aUnoSettings.CustomCss;
    m_aUiTopics.clear();
    const auto aTopics = m_xProject->getTopics();
    for (const auto& xTopic : aTopics)
    {
        if (!xTopic.is())
            continue;
        GuideTopic aTopic;
        aTopic.aId = xTopic->getId();
        aTopic.aTitle = xTopic->getTitle();
        aTopic.aParent = xTopic->getParentId();
        aTopic.aKeywords = xTopic->getKeywords();
        aTopic.aDescription = xTopic->getDescription();
        aTopic.eStatus = xTopic->getStatus() == css::guide::TopicStatus_DONE
                             ? guide::TopicStatus::Done
                             : guide::TopicStatus::Draft;
        aTopic.bExcluded = xTopic->isExcluded();
        m_aUiTopics.push_back(std::move(aTopic));
    }
    m_bCacheValid = true;
}

bool GuidePanel::HasProjectFile() const
{
    EnsureCache();
    if (m_aUiUrl.isEmpty() || !m_xProject.is())
        return false;
    try
    {
        const auto xRegistry = css::guide::theFormatRegistry::get(
            comphelper::getProcessComponentContext());
        const auto xFormat = xRegistry.is()
                                 ? xRegistry->getFormat(m_xProject->getFormatId())
                                 : nullptr;
        if (xFormat.is() && !xFormat->canWrite(m_aUiUrl))
            return false;
    }
    catch (const css::uno::Exception&)
    {
    }
    return true;
}

OUString GuidePanel::ProjectUrl() const
{
    EnsureCache();
    return m_aUiUrl;
}

OUString GuidePanel::ProjectName() const
{
    EnsureCache();
    return m_aUiTitle;
}

const GuideProjectSettings& GuidePanel::ProjectSettings() const
{
    EnsureCache();
    return m_aUiSettings;
}

bool GuidePanel::IsModified() const
{
    return m_xProject.is() && m_xProject->isModified();
}

bool GuidePanel::HasTopics() const
{
    EnsureCache();
    return !m_aUiTopics.empty();
}

const std::vector<GuideTopic>& GuidePanel::Topics() const
{
    EnsureCache();
    return m_aUiTopics;
}

const GuideTopic* GuidePanel::FindTopic(const OUString& rId) const
{
    EnsureCache();
    for (const GuideTopic& rTopic : m_aUiTopics)
        if (rTopic.aId == rId)
            return &rTopic;
    return nullptr;
}

const GuideTopic* GuidePanel::CurrentTopic() const
{
    if (m_sCurrentId.isEmpty())
        return nullptr;
    return FindTopic(m_sCurrentId);
}

void GuidePanel::MarkModified()
{
    if (!m_xProject.is())
        return;
    if (!m_xProject->isModified())
    {
        m_xProject->setModified(true);
        NotifyChanged();
    }
}

com::sun::star::uno::Sequence<GuideBlock> GuidePanel::EditorBlocks() const
{
    if (!m_xEditor)
        return {};
    const OUString aMarkdown = m_xEditor->SaveMarkdown();
    const auto aParas = content::ParseMarkdown(aMarkdown);
    return BlocksToSeq(content::ToBlocks(aParas));
}

com::sun::star::uno::Reference<css::guide::XGuideContent>
    GuidePanel::CreateContentFromEditor() const
{
    return m_xProjectFactory->createContent(EditorBlocks());
}

OUString GuidePanel::CurrentTopicMarkdown() const
{
    if (m_sCurrentId.isEmpty() || !m_xProject.is())
        return OUString();
    const auto xTopic = m_xProject->getTopic(m_sCurrentId);
    if (!xTopic.is())
        return OUString();
    const auto xContent = xTopic->getContent();
    if (!xContent.is())
        return OUString();
    return SeqBlocksToMarkdown(xContent->getBlocks());
}

void GuidePanel::CommitCurrentTopic()
{
    if (m_sCurrentId.isEmpty() || !m_xEditor || !m_xProject.is())
        return;
    const auto xTopic = m_xProject->getTopic(m_sCurrentId);
    if (!xTopic.is())
        return;
    const auto xNewContent = CreateContentFromEditor();
    const auto xCurrent = xTopic->getContent();
    if (xCurrent.is() && xCurrent->equals(xNewContent))
        return;
    xTopic->setContent(xNewContent);
}

void GuidePanel::NotifyTopicListChanged()
{
    if (mpTopicListListener)
        mpTopicListListener->TopicListChanged();
}

void GuidePanel::NotifyCurrentTopicChanged()
{
    if (mpTopicListListener)
        mpTopicListListener->CurrentTopicChanged(m_sCurrentId);
}

void GuidePanel::NotifyTopicTitleChanged(const OUString& rId, const OUString& rTitle)
{
    if (mpTopicListListener)
        mpTopicListListener->TopicTitleChanged(rId, rTitle);
}

void GuidePanel::SelectTopic(const OUString& rId)
{
    if (rId.isEmpty() || rId == m_sCurrentId || !m_xProject.is()
        || !m_xProject->getTopic(rId).is())
        return;
    CommitCurrentTopic();
    ShowTopic(rId);
}

void GuidePanel::ShowTopic(const OUString& rId)
{
    if (!m_xProject.is())
        return;
    const auto xTopic = m_xProject->getTopic(rId);
    if (!xTopic.is())
        return;
    m_bSyncing = true;
    m_sCurrentId = rId;
    if (m_xTitle)
        m_xTitle->set_text(xTopic->getTitle());
    if (m_xEditor)
    {
        m_xEditor->LoadMarkdown(CurrentTopicMarkdown());
        m_xEditor->ScrollToTop();
    }
    m_bSyncing = false;
    NotifyCurrentTopicChanged();
    NotifyFormatChanged();
    UpdateEditorScrollBar();
}

void GuidePanel::NewProject()
{
    m_xProject = m_xProjectFactory->createProject();
    m_sCurrentId.clear();
    InvalidateCache();
    EnsureCache();
    NotifyTopicListChanged();
    if (HasTopics())
        ShowTopic(m_aUiTopics.front().aId);
    else
        NotifyCurrentTopicChanged();
    NotifyChanged();
}

bool GuidePanel::OpenProject(const OUString& rUrl)
{
    try
    {
        auto xNewProject = m_xProjectFactory->createProject();
        xNewProject->loadFromURL(rUrl);
        m_xProject = xNewProject;
    }
    catch (const css::uno::Exception& rException)
    {
        Say(rException.Message);
        return false;
    }
    m_sCurrentId.clear();
    InvalidateCache();
    EnsureCache();
    NotifyTopicListChanged();
    if (HasTopics())
    {
        OUString aStartId = m_aUiSettings.aStartTopic;
        if (aStartId.isEmpty() || !FindTopic(aStartId))
            aStartId = m_aUiTopics.front().aId;
        ShowTopic(aStartId);
    }
    else
        NotifyCurrentTopicChanged();
    NotifyChanged();
    return true;
}

bool GuidePanel::SaveProject(const OUString& rUrl)
{
    CommitCurrentTopic();
    try
    {
        m_xProject->storeToURL(rUrl);
    }
    catch (const css::uno::Exception& rException)
    {
        Say(rException.Message);
        return false;
    }
    InvalidateCache();
    NotifyChanged();
    return true;
}

bool GuidePanel::ApplyProjectSettings(const GuideProjectSettings& rSettings, OUString& rError)
{
    GuideProjectSettings aSettings = rSettings;
    aSettings.aTitle = aSettings.aTitle.trim();
    aSettings.aVersion = aSettings.aVersion.trim();
    aSettings.aAuthor = aSettings.aAuthor.trim();
    aSettings.aLanguage = aSettings.aLanguage.trim();
    aSettings.aCustomCss = aSettings.aCustomCss.trim();
    if (aSettings.aTemplate.isEmpty())
        aSettings.aTemplate = u"classic"_ustr;
    if (!aSettings.aStartTopic.isEmpty() && !m_xProject->getTopic(aSettings.aStartTopic).is())
        aSettings.aStartTopic.clear();
    if (!aSettings.aCustomCss.isEmpty())
    {
        bool bHasAsset = false;
        const auto aNames = m_xProject->getAssetNames();
        for (const auto& rName : aNames)
        {
            if (rName == aSettings.aCustomCss)
            {
                bHasAsset = true;
                break;
            }
        }
        if (!bHasAsset)
        {
            OUString aUrl = aSettings.aCustomCss;
            if (!aUrl.startsWith(u"file:"))
            {
                OUString aConverted;
                if (aUrl.startsWith(u"/")
                    && osl::FileBase::getFileURLFromSystemPath(aUrl, aConverted)
                           == osl::FileBase::E_None)
                    aUrl = aConverted;
                else
                {
                    rError = u"Custom CSS file not found in the project"_ustr;
                    return false;
                }
            }
            osl::File aFile(aUrl);
            OString aData;
            if (aFile.open(osl_File_OpenFlag_Read) == osl::FileBase::E_None)
            {
                OStringBuffer aBuf;
                char aChunk[16384];
                sal_uInt64 nRead = 0;
                osl::FileBase::RC eRC;
                while ((eRC = aFile.read(aChunk, sizeof aChunk, nRead)) == osl::FileBase::E_None
                       && nRead)
                    aBuf.append(aChunk, static_cast<sal_Int32>(nRead));
                aFile.close();
                if (eRC == osl::FileBase::E_None)
                    aData = aBuf.makeStringAndClear();
            }
            if (aData.isEmpty())
            {
                rError = u"Cannot read the custom CSS file"_ustr;
                return false;
            }
            const OUString aAssetPath = AddAssetData(aData, aUrl);
            if (aAssetPath.isEmpty())
            {
                rError = u"Cannot read the custom CSS file"_ustr;
                return false;
            }
            aSettings.aCustomCss = aAssetPath;
        }
    }
    css::guide::GuideProjectSettings aUnoSettings;
    aUnoSettings.Title = aSettings.aTitle;
    aUnoSettings.Version = aSettings.aVersion;
    aUnoSettings.Author = aSettings.aAuthor;
    aUnoSettings.Language = aSettings.aLanguage;
    aUnoSettings.StartTopic = aSettings.aStartTopic;
    aUnoSettings.Template = aSettings.aTemplate;
    aUnoSettings.CustomCss = aSettings.aCustomCss;
    m_xProject->setSettings(aUnoSettings);
    InvalidateCache();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::ApplyTopicProperties(const OUString& rOldId, const TopicProperties& rProps,
                                      OUString& rError)
{
    CommitCurrentTopic();
    auto xTopic = m_xProject->getTopic(rOldId);
    if (!xTopic.is())
    {
        rError = u"Topic not found"_ustr;
        return false;
    }
    const OUString aNewId = rProps.aId.trim();
    const OUString aTitle = rProps.aTitle.trim();
    if (aTitle.isEmpty())
    {
        rError = u"Topic title cannot be empty"_ustr;
        return false;
    }
    if (!IsValidTopicIdUi(aNewId))
    {
        rError = u"Topic id may contain only A-Z, a-z, 0-9, '-' and '_' and cannot be empty"_ustr;
        return false;
    }
    const bool bIdChanged = aNewId != rOldId;
    if (bIdChanged)
    {
        if (m_xProject->getTopic(aNewId).is())
        {
            rError = u"A topic with this id already exists"_ustr;
            return false;
        }
        if (!m_xProject->renameTopicId(rOldId, aNewId))
        {
            rError = u"Topic not found"_ustr;
            return false;
        }
        xTopic = m_xProject->getTopic(aNewId);
        if (!xTopic.is())
            return false;
        if (m_sCurrentId == rOldId)
            m_sCurrentId = aNewId;
    }
    xTopic->setTitle(aTitle);
    xTopic->setKeywords(rProps.aKeywords.trim());
    xTopic->setDescription(rProps.aDescription.trim());
    xTopic->setStatus(rProps.eStatus == guide::TopicStatus::Done
                          ? css::guide::TopicStatus_DONE
                          : css::guide::TopicStatus_DRAFT);
    xTopic->setExcluded(rProps.bExcluded);
    if (!m_sCurrentId.isEmpty() && m_sCurrentId == xTopic->getId())
    {
        if (m_xTitle)
        {
            m_bSyncing = true;
            m_xTitle->set_text(aTitle);
            m_bSyncing = false;
        }
        if (bIdChanged && m_xEditor)
        {
            m_xEditor->LoadMarkdown(CurrentTopicMarkdown());
            m_xEditor->ScrollToTop();
        }
    }
    InvalidateCache();
    NotifyTopicListChanged();
    NotifyCurrentTopicChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::MoveTopicUp()
{
    if (m_sCurrentId.isEmpty() || !m_xProject->moveTopicUp(m_sCurrentId))
        return false;
    InvalidateCache();
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::MoveTopicDown()
{
    if (m_sCurrentId.isEmpty() || !m_xProject->moveTopicDown(m_sCurrentId))
        return false;
    InvalidateCache();
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::PromoteTopic()
{
    if (m_sCurrentId.isEmpty() || !m_xProject->promoteTopic(m_sCurrentId))
        return false;
    InvalidateCache();
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::DemoteTopic()
{
    if (m_sCurrentId.isEmpty() || !m_xProject->demoteTopic(m_sCurrentId))
        return false;
    InvalidateCache();
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::DuplicateTopic()
{
    if (m_sCurrentId.isEmpty())
        return false;
    CommitCurrentTopic();
    const OUString aNewId = m_xProject->duplicateTopic(m_sCurrentId);
    if (aNewId.isEmpty())
        return false;
    InvalidateCache();
    NotifyTopicListChanged();
    ShowTopic(aNewId);
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::CanMoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                                      bool bAfter) const
{
    return m_xProject->canMoveTopicRelative(rId, rTargetId, bInto, bAfter);
}

bool GuidePanel::MoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                                   bool bAfter)
{
    if (!m_xProject->moveTopicRelative(rId, rTargetId, bInto, bAfter))
        return false;
    InvalidateCache();
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

std::vector<std::pair<OUString, OUString>> GuidePanel::TopicPathChoices() const
{
    EnsureCache();
    std::vector<std::pair<OUString, OUString>> aResult;
    std::map<OUString, const GuideTopic*> aById;
    for (const GuideTopic& rTopic : m_aUiTopics)
        aById[rTopic.aId] = &rTopic;
    for (const GuideTopic& rTopic : m_aUiTopics)
    {
        std::vector<OUString> aParts;
        const GuideTopic* pCurrent = &rTopic;
        std::set<const GuideTopic*> aSeen;
        while (pCurrent && aSeen.insert(pCurrent).second)
        {
            aParts.push_back(pCurrent->aTitle);
            if (pCurrent->aParent.isEmpty())
                break;
            auto it = aById.find(pCurrent->aParent);
            pCurrent = it == aById.end() ? nullptr : it->second;
        }
        OUString aPath;
        for (auto it = aParts.rbegin(); it != aParts.rend(); ++it)
        {
            if (!aPath.isEmpty())
                aPath += u" / "_ustr;
            aPath += *it;
        }
        aResult.emplace_back(rTopic.aId, aPath);
    }
    return aResult;
}

std::vector<OUString> GuidePanel::DefaultExportTopics() const
{
    std::vector<OUString> aResult;
    if (!m_xProject.is())
        return aResult;
    const auto aIds = m_xProject->getDefaultExportTopicIds();
    aResult.reserve(static_cast<size_t>(aIds.getLength()));
    for (const auto& rId : aIds)
        aResult.push_back(rId);
    return aResult;
}

void GuidePanel::AddTopic(bool bChild)
{
    CommitCurrentTopic();
    const OUString aTitle = u"Topic "_ustr
                            + OUString::number(m_xProject->getTopics().getLength() + 1);
    const OUString aParent = bChild ? m_sCurrentId : OUString();
    const auto xTopic = m_xProject->createTopic(aTitle, aParent, {});
    if (!xTopic.is())
        return;
    const OUString aId = xTopic->getId();
    InvalidateCache();
    NotifyTopicListChanged();
    ShowTopic(aId);
    MarkModified();
    NotifyChanged();
    if (m_xTitle)
    {
        m_xTitle->grab_focus();
        m_xTitle->select_region(0, m_xTitle->get_text().getLength());
    }
    FocusEditor();
}

void GuidePanel::AddTopicFromTemplate(const OUString& rTitle,
                                      const com::sun::star::uno::Sequence<GuideBlock>& rContent,
                                      bool bChild)
{
    CommitCurrentTopic();
    const OUString aTitle = rTitle.trim().isEmpty()
                                ? u"Topic "_ustr
                                      + OUString::number(m_xProject->getTopics().getLength() + 1)
                                : rTitle.trim();
    const OUString aParent = bChild ? m_sCurrentId : OUString();
    const auto xTopic = m_xProject->createTopic(aTitle, aParent, rContent);
    if (!xTopic.is())
        return;
    const OUString aId = xTopic->getId();
    InvalidateCache();
    NotifyTopicListChanged();
    ShowTopic(aId);
    MarkModified();
    NotifyChanged();
    FocusEditor();
}

std::vector<TopicTemplateInfo> GuidePanel::TopicTemplates() const
{
    std::vector<TopicTemplateInfo> aResult;
    const auto xEngine = css::guide::theTemplateEngine::get(
        comphelper::getProcessComponentContext());
    if (!xEngine.is())
        return aResult;
    const auto aTemplates = xEngine->getTemplates();
    aResult.reserve(static_cast<size_t>(aTemplates.getLength()));
    for (const auto& rTemplate : aTemplates)
    {
        TopicTemplateInfo aInfo;
        aInfo.aId = rTemplate.Id;
        aInfo.aName = rTemplate.Name;
        aInfo.aTitle = rTemplate.Title;
        aInfo.aContent = rTemplate.Content;
        aResult.push_back(std::move(aInfo));
    }
    return aResult;
}

OUString GuidePanel::PreviewTemplateText(
    const OUString& rTitle, const com::sun::star::uno::Sequence<GuideBlock>& rContent) const
{
    const auto xEngine = css::guide::theTemplateEngine::get(
        comphelper::getProcessComponentContext());
    if (!xEngine.is() || !m_xProject.is())
        return OUString();
    const auto xContent = m_xProjectFactory->createContent(rContent);
    const auto xRendered = xEngine->renderContentForTitle(xContent, m_xProject, rTitle);
    if (!xRendered.is())
        return OUString();
    return SeqBlocksToMarkdown(xRendered->getBlocks());
}

bool GuidePanel::ImportDocument(const OUString& rUrl, int nSplitLevel, bool bReplace,
                                sal_Int32& rCount, OUString& rError)
{
    CommitCurrentTopic();
    const auto xRegistry = css::guide::theImportRegistry::get(
        comphelper::getProcessComponentContext());
    const auto xImporter = xRegistry.is() ? xRegistry->findImporter(rUrl) : nullptr;
    if (!xImporter.is())
    {
        rError = u"Unsupported document format"_ustr;
        return false;
    }
    const sal_Int32 nBefore = m_xProject->getTopics().getLength();
    OUString aFirstId;
    try
    {
        aFirstId = xImporter->importIntoProject(m_xProject, rUrl, nSplitLevel, bReplace);
    }
    catch (const css::uno::Exception& rException)
    {
        rError = rException.Message;
        return false;
    }
    const sal_Int32 nAfter = m_xProject->getTopics().getLength();
    rCount = bReplace ? nAfter : std::max<sal_Int32>(0, nAfter - nBefore);
    InvalidateCache();
    NotifyTopicListChanged();
    if (!aFirstId.isEmpty())
        ShowTopic(aFirstId);
    else if (HasTopics())
        ShowTopic(m_aUiTopics.front().aId);
    MarkModified();
    NotifyChanged();
    return true;
}

void GuidePanel::RequestRenameTopic()
{
    if (m_sCurrentId.isEmpty() || !m_xTitle)
        return;
    m_xTitle->grab_focus();
    m_xTitle->select_region(0, m_xTitle->get_text().getLength());
}

void GuidePanel::DeleteTopic()
{
    if (m_sCurrentId.isEmpty())
        return;
    const OUString aOld = m_sCurrentId;
    m_xProject->removeTopic(aOld);
    m_sCurrentId.clear();
    InvalidateCache();
    EnsureCache();
    NotifyTopicListChanged();
    if (HasTopics())
        ShowTopic(m_aUiTopics.front().aId);
    else
    {
        if (m_xTitle)
            m_xTitle->set_text(OUString());
        if (m_xEditor)
        {
            m_xEditor->LoadMarkdown(OUString());
            m_xEditor->ScrollToTop();
        }
        NotifyCurrentTopicChanged();
        NotifyFormatChanged();
        UpdateEditorScrollBar();
    }
    MarkModified();
    NotifyChanged();
}

OUString GuidePanel::LinkTooltip(const OUString& rTarget) const
{
    if (rTarget.isEmpty())
        return OUString();
    if (rTarget.startsWith(u"topic:"))
    {
        if (!m_xProject.is())
            return rTarget;
        OUString aRest = rTarget.copy(6);
        const sal_Int32 nHash = aRest.indexOf(u'#');
        const OUString aId = nHash >= 0 ? aRest.copy(0, nHash) : aRest;
        const OUString aAnchor = nHash >= 0 ? aRest.copy(nHash + 1) : OUString();
        const auto xTopic = m_xProject->getTopic(aId);
        if (!xTopic.is())
            return rTarget;
        OUString aText = u"Topic: "_ustr + xTopic->getTitle();
        if (!aAnchor.isEmpty())
            aText += u" — section: "_ustr + aAnchor;
        return aText;
    }
    if (rTarget.startsWith(u"#"))
    {
        const OUString aAnchor = rTarget.copy(1);
        OUString aTitle;
        if (!m_sCurrentId.isEmpty() && m_xProject.is())
        {
            const auto xTopic = m_xProject->getTopic(m_sCurrentId);
            if (xTopic.is())
                aTitle = xTopic->getTitle();
        }
        OUString aText = aTitle.isEmpty() ? u"Topic"_ustr : u"Topic: "_ustr + aTitle;
        if (!aAnchor.isEmpty())
            aText += u" — section: "_ustr + aAnchor;
        return aText;
    }
    return rTarget;
}

void GuidePanel::ActivateLink(const OUString& rTarget)
{
    if (rTarget.isEmpty())
        return;
    if (rTarget.startsWith(u"#"))
    {
        if (!m_xEditor || !m_xEditor->GoToAnchor(rTarget.copy(1)))
            Say(u"Anchor not found"_ustr);
        return;
    }
    if (rTarget.startsWith(u"topic:"))
    {
        OUString aRest = rTarget.copy(6);
        const sal_Int32 nHash = aRest.indexOf(u'#');
        const OUString aId = nHash >= 0 ? aRest.copy(0, nHash) : aRest;
        const OUString aAnchor = nHash >= 0 ? aRest.copy(nHash + 1) : OUString();
        if (aId.isEmpty())
        {
            if (!m_xEditor || !m_xEditor->GoToAnchor(aAnchor))
                Say(u"Anchor not found"_ustr);
            return;
        }
        if (!m_xProject->getTopic(aId).is())
        {
            Say(u"Topic not found"_ustr);
            return;
        }
        if (aId != m_sCurrentId)
        {
            CommitCurrentTopic();
            ShowTopic(aId);
        }
        if (!aAnchor.isEmpty())
        {
            if (!m_xEditor || !m_xEditor->GoToAnchor(aAnchor))
                Say(u"Anchor not found"_ustr);
        }
        FocusEditor();
        return;
    }
    if (m_aExternalLinkHdl)
        m_aExternalLinkHdl(rTarget);
}

void GuidePanel::InsertLink(const OUString& rText, const OUString& rTarget)
{
    if (m_xEditor)
    {
        m_xEditor->InsertLink(rText, rTarget);
        MarkModified();
        NotifyFormatChanged();
    }
    FocusEditor();
}

void GuidePanel::InsertAnchor(const OUString& rName)
{
    if (m_xEditor)
    {
        m_xEditor->InsertAnchor(rName);
        MarkModified();
        NotifyFormatChanged();
    }
    FocusEditor();
}

OUString GuidePanel::AddAssetData(const OString& rData, const OUString& rSuggestedName)
{
    if (!m_xProject.is() || rData.isEmpty())
        return OUString();
    try
    {
        const OUString aPath = m_xProject->addAsset(BytesToSeq(rData), rSuggestedName);
        if (!aPath.isEmpty())
            MarkModified();
        return aPath;
    }
    catch (const css::uno::Exception&)
    {
        return OUString();
    }
}

bool GuidePanel::InsertImageFile(const OUString& rFileUrl, const OUString& rCaption,
                                 sal_Int32 nWidthPx, OUString& rError)
{
    OUString aUrl = rFileUrl;
    if (!aUrl.startsWith(u"file:"))
    {
        OUString aConverted;
        if (osl::FileBase::getFileURLFromSystemPath(aUrl, aConverted) == osl::FileBase::E_None)
            aUrl = aConverted;
    }
    OString aData;
    {
        osl::File aFile(aUrl);
        if (aFile.open(osl_File_OpenFlag_Read) != osl::FileBase::E_None)
        {
            rError = u"Cannot read the image file"_ustr;
            return false;
        }
        OStringBuffer aBuf;
        char aChunk[16384];
        sal_uInt64 nRead = 0;
        osl::FileBase::RC eRC;
        while ((eRC = aFile.read(aChunk, sizeof aChunk, nRead)) == osl::FileBase::E_None
               && nRead)
            aBuf.append(aChunk, static_cast<sal_Int32>(nRead));
        aFile.close();
        if (eRC != osl::FileBase::E_None)
        {
            rError = u"Cannot read the image file"_ustr;
            return false;
        }
        aData = aBuf.makeStringAndClear();
    }
    if (aData.isEmpty())
    {
        rError = u"The image file is empty"_ustr;
        return false;
    }
    const OUString aAssetPath = AddAssetData(aData, aUrl);
    if (aAssetPath.isEmpty())
    {
        rError = u"Cannot add the image to the project"_ustr;
        return false;
    }
    if (m_xEditor)
    {
        m_xEditor->InsertImage(aAssetPath, rCaption, nWidthPx);
        MarkModified();
        NotifyFormatChanged();
    }
    NotifyChanged();
    FocusEditor();
    return true;
}

std::vector<std::pair<OUString, OUString>> GuidePanel::TopicChoices() const
{
    EnsureCache();
    std::vector<std::pair<OUString, OUString>> aResult;
    for (const GuideTopic& rTopic : m_aUiTopics)
        aResult.emplace_back(rTopic.aId, rTopic.aTitle);
    return aResult;
}

std::vector<std::pair<OUString, OUString>> GuidePanel::SnippetChoices() const
{
    std::vector<std::pair<OUString, OUString>> aResult;
    const auto aSnippets = m_xProject->getSnippets();
    for (const auto& rSnippet : aSnippets)
        aResult.emplace_back(rSnippet.Id, rSnippet.Name);
    return aResult;
}

void GuidePanel::SaveSnippet(const OUString& rTitle, const OUString& rContent)
{
    m_xProject->addSnippet(rTitle, rContent);
    InvalidateCache();
    MarkModified();
    NotifyChanged();
}

void GuidePanel::InsertSnippet(const OUString& rId)
{
    if (!m_xEditor)
        return;
    const auto aSnippets = m_xProject->getSnippets();
    const css::guide::GuideSnippet* pSnippet = nullptr;
    for (const auto& rSnippet : aSnippets)
    {
        if (rSnippet.Id == rId)
        {
            pSnippet = &rSnippet;
            break;
        }
    }
    if (!pSnippet)
        return;
    m_xEditor->InsertPlainText(pSnippet->Content);
    MarkModified();
    NotifyFormatChanged();
    FocusEditor();
}

void GuidePanel::DeleteSnippet(const OUString& rId)
{
    m_xProject->removeSnippet(rId);
    InvalidateCache();
    MarkModified();
    NotifyChanged();
}

void GuidePanel::ToggleBold()
{
    if (m_xEditor)
        m_xEditor->ToggleBold();
    FocusEditor();
}

void GuidePanel::ToggleItalic()
{
    if (m_xEditor)
        m_xEditor->ToggleItalic();
    FocusEditor();
}

void GuidePanel::ToggleUnderline()
{
    if (m_xEditor)
        m_xEditor->ToggleUnderline();
    FocusEditor();
}

void GuidePanel::ToggleStrikeout()
{
    if (m_xEditor)
        m_xEditor->ToggleStrikeout();
    FocusEditor();
}

void GuidePanel::ToggleSuperscript()
{
    if (m_xEditor)
        m_xEditor->ToggleSuperscript();
    FocusEditor();
}

void GuidePanel::ToggleSubscript()
{
    if (m_xEditor)
        m_xEditor->ToggleSubscript();
    FocusEditor();
}

void GuidePanel::ApplyParagraphStyle(ParagraphStyle eStyle)
{
    if (m_xEditor)
        m_xEditor->ApplyParagraphStyle(eStyle);
    FocusEditor();
}

void GuidePanel::ApplyAlignment(int nAlign)
{
    if (m_xEditor)
        m_xEditor->ApplyAlignment(nAlign);
    FocusEditor();
}

void GuidePanel::ChangeIndent(int nDelta)
{
    if (m_xEditor)
        m_xEditor->ChangeIndent(nDelta);
    FocusEditor();
}

void GuidePanel::ToggleBulletList()
{
    if (m_xEditor)
        m_xEditor->ToggleBulletList();
    FocusEditor();
}

void GuidePanel::ToggleNumberedList()
{
    if (m_xEditor)
        m_xEditor->ToggleNumberedList();
    FocusEditor();
}

void GuidePanel::InsertHorizontalRule()
{
    if (m_xEditor)
        m_xEditor->InsertHorizontalRule();
    FocusEditor();
}

void GuidePanel::UndoEdit()
{
    if (m_xEditor)
        m_xEditor->UndoEdit();
}

void GuidePanel::RedoEdit()
{
    if (m_xEditor)
        m_xEditor->RedoEdit();
}

void GuidePanel::CutSelection()
{
    if (m_xEditor)
        m_xEditor->CutSelection();
}

void GuidePanel::CopySelection()
{
    if (m_xEditor)
        m_xEditor->CopySelection();
}

void GuidePanel::PasteSelection()
{
    if (m_xEditor)
        m_xEditor->PasteSelection();
}

void GuidePanel::SelectAllText()
{
    if (m_xEditor)
        m_xEditor->SelectAllText();
}

void GuidePanel::FocusEditor()
{
    if (m_xEditor)
        m_xEditor->GrabFocus();
}

void GuidePanel::UpdateEditorScrollBar()
{
    if (m_bSyncing)
        return;
    if (!m_xEditorScroll || !m_xEditor)
        return;
    EditEngine* pEngine = m_xEditor->GetEditEngine();
    EditView* pView = m_xEditor->GetEditView();
    if (!pEngine || !pView)
        return;
    const tools::Rectangle aVis = pView->GetVisArea();
    const Size aOut = pView->GetOutputArea().GetSize();
    if (aOut.Height() <= 0)
        return;
    const int nVUpper = static_cast<int>(pEngine->GetTextHeight());
    int nVCurrentDocPos = aVis.Top();
    const int nMaxPos = std::max(0, nVUpper - static_cast<int>(aOut.Height()));
    nVCurrentDocPos = std::clamp(nVCurrentDocPos, 0, nMaxPos);
    const int nVStepIncrement = std::max(1, static_cast<int>(aOut.Height()) * 2 / 10);
    const int nVPageIncrement = std::max(1, static_cast<int>(aOut.Height()) * 8 / 10);
    int nVPageSize = static_cast<int>(aOut.Height());
    nVPageSize = std::min(nVPageSize, std::max(0, nVUpper));
    if (nVPageSize < 1)
        nVPageSize = 1;
    m_bSyncingScroll = true;
    m_xEditorScroll->vadjustment_configure(nVCurrentDocPos, std::max(nVUpper, nVPageSize),
                                           nVStepIncrement, nVPageIncrement, nVPageSize);
    if (aVis.Top() != nVCurrentDocPos)
    {
        pView->SetVisArea(tools::Rectangle(Point(0, nVCurrentDocPos), aVis.GetSize()));
        pView->Invalidate();
    }
    m_bSyncingScroll = false;
}

IMPL_LINK_NOARG(GuidePanel, EditorScrollHdl, weld::ScrolledWindow&, void)
{
    if (m_bSyncingScroll || !m_xEditor)
        return;
    EditView* pView = m_xEditor->GetEditView();
    if (!pView)
        return;
    const tools::Rectangle aVis = pView->GetVisArea();
    const int nValue = m_xEditorScroll->vadjustment_get_value();
    if (aVis.Top() == nValue)
        return;
    pView->SetVisArea(tools::Rectangle(Point(0, nValue), aVis.GetSize()));
    pView->Invalidate();
}

IMPL_LINK_NOARG(GuidePanel, TitleChangedHdl, weld::TextWidget&, void)
{
    if (m_bSyncing || !m_xTitle || !m_xProject.is() || m_sCurrentId.isEmpty())
        return;
    const auto xTopic = m_xProject->getTopic(m_sCurrentId);
    if (!xTopic.is())
        return;
    const OUString aTitle = m_xTitle->get_text();
    if (xTopic->getTitle() == aTitle)
        return;
    xTopic->setTitle(aTitle);
    if (m_bCacheValid)
    {
        for (GuideTopic& rTopic : m_aUiTopics)
        {
            if (rTopic.aId == m_sCurrentId)
            {
                rTopic.aTitle = aTitle;
                break;
            }
        }
    }
    NotifyTopicTitleChanged(m_sCurrentId, aTitle);
    NotifyChanged();
}

IMPL_LINK_NOARG(GuidePanel, EditorModifiedHdl, LinkParamNone*, void)
{
    if (m_bSyncing)
        return;
    MarkModified();
    NotifyFormatChanged();
    UpdateEditorScrollBar();
}

IMPL_LINK_NOARG(GuidePanel, AutosaveHdl, Timer*, void)
{
    if (m_bSyncing || !m_xProject.is() || !m_xProject->isModified()
        || m_xProject->getUrl().isEmpty() || !HasProjectFile())
        return;
    if (SaveProject(m_xProject->getUrl()))
        Say(u"Autosaved"_ustr);
}

bool GuidePanel::ExportProject(const OUString& rOutputUrl, const ExportOptions& rOptions,
                               OUString& rError)
{
    if (!m_xProject.is())
    {
        rError = u"Cannot export the project"_ustr;
        return false;
    }
    CommitCurrentTopic();
    const auto xRegistry = css::guide::theExportRegistry::get(
        comphelper::getProcessComponentContext());
    const auto xExporter = xRegistry.is() ? xRegistry->getExporter(rOptions.aFormatId) : nullptr;
    if (!xExporter.is())
    {
        rError = u"Unknown export format"_ustr;
        return false;
    }
    css::uno::Sequence<OUString> aTopicIds(static_cast<sal_Int32>(rOptions.aIncluded.size()));
    for (size_t i = 0; i < rOptions.aIncluded.size(); ++i)
        aTopicIds.getArray()[i] = rOptions.aIncluded[i];
    try
    {
        xExporter->exportProject(m_xProject, rOutputUrl, aTopicIds);
    }
    catch (const css::uno::Exception& rException)
    {
        rError = rException.Message;
        return false;
    }
    return true;
}

bool GuidePanel::PrintProject(bool bCurrentTopic, OUString& rError)
{
    if (!m_xProject.is())
    {
        rError = u"Cannot print the project"_ustr;
        return false;
    }
    CommitCurrentTopic();
    std::vector<OUString> aSelected;
    if (bCurrentTopic)
    {
        if (m_sCurrentId.isEmpty())
        {
            rError = u"No topic is selected"_ustr;
            return false;
        }
        aSelected.push_back(m_sCurrentId);
    }
    else
        aSelected = DefaultExportTopics();
    css::uno::Sequence<OUString> aTopicIds(static_cast<sal_Int32>(aSelected.size()));
    for (size_t i = 0; i < aSelected.size(); ++i)
        aTopicIds.getArray()[i] = aSelected[i];
    try
    {
        css::guide::thePrinter::get(comphelper::getProcessComponentContext())
            ->printProject(m_xProject, aTopicIds);
    }
    catch (const css::uno::Exception& rException)
    {
        rError = rException.Message;
        return false;
    }
    return true;
}

}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
