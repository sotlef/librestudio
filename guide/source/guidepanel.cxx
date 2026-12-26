/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guidepanel.hxx"

#include "guideeditor.hxx"
#include "guidetemplate.hxx"

#include <osl/detail/file.h>
#include <osl/file.hxx>
#include <rtl/strbuf.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>
#include <vcl/svapp.hxx>
#include <vcl/weld/ScrolledWindow.hxx>
#include <vcl/weld/Widget.hxx>

#include <algorithm>
#include <set>

namespace guide
{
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
                                    const OString* pData = m_aProject.FindAsset(rPath);
                                    return pData ? *pData : OString();
                                });
    m_xEditor->SetLinkActivateHdl([this](const OUString& rTarget)
                                  { ActivateLink(rTarget); });
    m_xEditor->SetScrollChangeHdl([this] { UpdateEditorScrollBar(); });
    if (m_xEditorScroll)
        m_xEditorScroll->connect_vadjustment_value_changed(
            LINK(this, GuidePanel, EditorScrollHdl));

    if (m_xTitle)
        m_xTitle->connect_changed(LINK(this, GuidePanel, TitleChangedHdl));

    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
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

void GuidePanel::MarkModified()
{
    if (!m_aProject.IsModified())
    {
        m_aProject.SetModified(true);
        NotifyChanged();
    }
}

void GuidePanel::CommitCurrentTopic()
{
    if (m_sCurrentId.isEmpty() || !m_xEditor)
        return;
    if (GuideTopic* pTopic = m_aProject.Find(m_sCurrentId))
        pTopic->aContent = m_xEditor->SaveMarkdown();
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
    if (rId.isEmpty() || rId == m_sCurrentId || !m_aProject.Find(rId))
        return;
    CommitCurrentTopic();
    ShowTopic(rId);
}

void GuidePanel::ShowTopic(const OUString& rId)
{
    const GuideTopic* pTopic = m_aProject.Find(rId);
    if (!pTopic)
        return;
    m_bSyncing = true;
    m_sCurrentId = rId;
    if (m_xTitle)
        m_xTitle->set_text(pTopic->aTitle);
    if (m_xEditor)
    {
        m_xEditor->LoadMarkdown(pTopic->aContent);
        m_xEditor->ScrollToTop();
    }
    m_bSyncing = false;
    NotifyCurrentTopicChanged();
    NotifyFormatChanged();
    UpdateEditorScrollBar();
}

void GuidePanel::NewProject()
{
    m_aProject.Reset();
    m_sCurrentId.clear();
    NotifyTopicListChanged();
    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
    else
        NotifyCurrentTopicChanged();
    NotifyChanged();
}

bool GuidePanel::OpenProject(const OUString& rUrl)
{
    GuideProject aLoaded;
    OUString aError;
    if (!aLoaded.Load(rUrl, aError))
    {
        Say(aError);
        return false;
    }
    m_aProject = std::move(aLoaded);
    m_sCurrentId.clear();
    NotifyTopicListChanged();
    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
    else
        NotifyCurrentTopicChanged();
    NotifyChanged();
    return true;
}

bool GuidePanel::SaveProject(const OUString& rUrl)
{
    CommitCurrentTopic();
    OUString aError;
    if (!m_aProject.Save(rUrl, aError))
    {
        Say(aError);
        return false;
    }
    NotifyChanged();
    return true;
}

const GuideTopic* GuidePanel::CurrentTopic() const
{
    if (m_sCurrentId.isEmpty())
        return nullptr;
    return m_aProject.Find(m_sCurrentId);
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
    if (!aSettings.aStartTopic.isEmpty() && !m_aProject.Find(aSettings.aStartTopic))
        aSettings.aStartTopic.clear();
    if (!aSettings.aCustomCss.isEmpty() && !m_aProject.FindAsset(aSettings.aCustomCss))
    {
        OUString aUrl = aSettings.aCustomCss;
        if (!aUrl.startsWith(u"file:"))
        {
            OUString aConverted;
            if (aUrl.startsWith(u"/")
                && osl::FileBase::getFileURLFromSystemPath(aUrl, aConverted) == osl::FileBase::E_None)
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
        aSettings.aCustomCss = m_aProject.AddAsset(aData, aUrl);
    }
    m_aProject.Settings() = std::move(aSettings);
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::ApplyTopicProperties(const OUString& rOldId, const TopicProperties& rProps,
                                      OUString& rError)
{
    CommitCurrentTopic();
    GuideTopic* pTopic = m_aProject.Find(rOldId);
    if (!pTopic)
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
    if (!IsValidTopicId(aNewId))
    {
        rError = u"Topic id may contain only A-Z, a-z, 0-9, '-' and '_' and cannot be empty"_ustr;
        return false;
    }
    const bool bIdChanged = aNewId != rOldId;
    if (bIdChanged)
    {
        if (m_aProject.Find(aNewId))
        {
            rError = u"A topic with this id already exists"_ustr;
            return false;
        }
        if (!m_aProject.RenameTopicId(rOldId, aNewId, rError))
            return false;
        pTopic = m_aProject.Find(aNewId);
        if (!pTopic)
            return false;
        if (m_sCurrentId == rOldId)
            m_sCurrentId = aNewId;
    }
    pTopic->aTitle = aTitle;
    pTopic->aKeywords = rProps.aKeywords.trim();
    pTopic->aDescription = rProps.aDescription.trim();
    pTopic->eStatus = rProps.eStatus;
    pTopic->bExcluded = rProps.bExcluded;
    if (m_sCurrentId == pTopic->aId)
    {
        if (m_xTitle)
        {
            m_bSyncing = true;
            m_xTitle->set_text(pTopic->aTitle);
            m_bSyncing = false;
        }
        if (bIdChanged && m_xEditor)
        {
            m_xEditor->LoadMarkdown(pTopic->aContent);
            m_xEditor->ScrollToTop();
        }
    }
    NotifyTopicListChanged();
    NotifyCurrentTopicChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::MoveTopicUp()
{
    if (m_sCurrentId.isEmpty() || !m_aProject.MoveTopicUp(m_sCurrentId))
        return false;
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::MoveTopicDown()
{
    if (m_sCurrentId.isEmpty() || !m_aProject.MoveTopicDown(m_sCurrentId))
        return false;
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::PromoteTopic()
{
    if (m_sCurrentId.isEmpty() || !m_aProject.PromoteTopic(m_sCurrentId))
        return false;
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::DemoteTopic()
{
    if (m_sCurrentId.isEmpty() || !m_aProject.DemoteTopic(m_sCurrentId))
        return false;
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
    const OUString aNewId = m_aProject.DuplicateTopic(m_sCurrentId);
    if (aNewId.isEmpty())
        return false;
    NotifyTopicListChanged();
    ShowTopic(aNewId);
    MarkModified();
    NotifyChanged();
    return true;
}

bool GuidePanel::CanMoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                                      bool bAfter) const
{
    return m_aProject.CanMoveTopicRelative(rId, rTargetId, bInto, bAfter);
}

bool GuidePanel::MoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                                   bool bAfter)
{
    if (!m_aProject.MoveTopicRelative(rId, rTargetId, bInto, bAfter))
        return false;
    NotifyTopicListChanged();
    MarkModified();
    NotifyChanged();
    return true;
}

std::vector<std::pair<OUString, OUString>> GuidePanel::TopicPathChoices() const
{
    std::vector<std::pair<OUString, OUString>> aResult;
    for (const GuideTopic& rTopic : m_aProject.Topics())
    {
        std::vector<OUString> aParts;
        const GuideTopic* pCurrent = &rTopic;
        std::set<const GuideTopic*> aSeen;
        while (pCurrent && aSeen.insert(pCurrent).second)
        {
            aParts.push_back(pCurrent->aTitle);
            if (pCurrent->aParent.isEmpty())
                break;
            pCurrent = m_aProject.Find(pCurrent->aParent);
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

void GuidePanel::AddTopic(bool bChild)
{
    CommitCurrentTopic();
    GuideTopic aTopic;
    aTopic.aId = m_aProject.NewId();
    aTopic.aTitle = u"Topic "_ustr + OUString::number(m_aProject.Topics().size() + 1);
    aTopic.aParent = bChild ? m_sCurrentId : OUString();
    m_aProject.Topics().push_back(std::move(aTopic));
    const OUString aId = m_aProject.Topics().back().aId;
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

void GuidePanel::AddTopicFromTemplate(const OUString& rTitle, const OUString& rContent,
                                      bool bChild)
{
    CommitCurrentTopic();
    GuideTopic aTopic;
    aTopic.aId = m_aProject.NewId();
    aTopic.aTitle = rTitle.trim().isEmpty()
                        ? u"Topic "_ustr + OUString::number(m_aProject.Topics().size() + 1)
                        : rTitle.trim();
    aTopic.aParent = bChild ? m_sCurrentId : OUString();
    aTopic.aContent = rContent;
    m_aProject.Topics().push_back(std::move(aTopic));
    const OUString aId = m_aProject.Topics().back().aId;
    NotifyTopicListChanged();
    ShowTopic(aId);
    MarkModified();
    NotifyChanged();
    FocusEditor();
}

OUString GuidePanel::PreviewTemplateText(const OUString& rTitle, const OUString& rContent) const
{
    GuideTopic aTopic;
    aTopic.aId = u"preview"_ustr;
    aTopic.aTitle = rTitle.trim().isEmpty() ? u"Topic"_ustr : rTitle.trim();
    return ExpandTemplateText(rContent, m_aProject, aTopic);
}

bool GuidePanel::ImportTopics(const std::vector<ImportedTopic>& rTopics,
                              const std::vector<ImportedAsset>& rAssets, bool bReplace,
                              OUString& rError)
{
    if (rTopics.empty())
    {
        rError = u"No topics were imported"_ustr;
        return false;
    }
    CommitCurrentTopic();
    if (bReplace)
    {
        m_aProject.ClearTopics();
        m_sCurrentId.clear();
    }
    std::vector<std::pair<OUString, OUString>> aAssetMap;
    for (const ImportedAsset& rAsset : rAssets)
    {
        const OUString aAssetPath = m_aProject.AddAsset(rAsset.aBytes, rAsset.aSource);
        aAssetMap.emplace_back(rAsset.aSource, aAssetPath);
    }
    OUString aFirstId;
    for (const ImportedTopic& rImported : rTopics)
    {
        GuideTopic aTopic;
        aTopic.aId = m_aProject.NewId();
        aTopic.aTitle = rImported.aTitle.trim().isEmpty() ? u"Imported"_ustr
                                                          : rImported.aTitle.trim();
        aTopic.aContent = rImported.aContent;
        for (const auto& [rSource, rAssetPath] : aAssetMap)
        {
            const OUString aFromLink = u"]("_ustr + rSource + u")"_ustr;
            const OUString aToLink = u"]("_ustr + rAssetPath + u")"_ustr;
            aTopic.aContent = aTopic.aContent.replaceAll(aFromLink, aToLink);
            const OUString aFromSrc = u"src=\""_ustr + rSource + u"\""_ustr;
            const OUString aToSrc = u"src=\""_ustr + rAssetPath + u"\""_ustr;
            aTopic.aContent = aTopic.aContent.replaceAll(aFromSrc, aToSrc);
        }
        m_aProject.Topics().push_back(std::move(aTopic));
        if (aFirstId.isEmpty())
            aFirstId = m_aProject.Topics().back().aId;
    }
    NotifyTopicListChanged();
    if (!aFirstId.isEmpty())
        ShowTopic(aFirstId);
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
    m_aProject.RemoveWithChildren(aOld);
    m_sCurrentId.clear();
    NotifyTopicListChanged();
    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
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
        if (!m_aProject.Find(aId))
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
    const OUString aAssetPath = m_aProject.AddAsset(aData, aUrl);
    if (m_xEditor)
    {
        m_xEditor->InsertImage(aAssetPath, rCaption, nWidthPx);
        MarkModified();
        NotifyFormatChanged();
    }
    FocusEditor();
    return true;
}

std::vector<std::pair<OUString, OUString>> GuidePanel::TopicChoices() const
{
    std::vector<std::pair<OUString, OUString>> aResult;
    for (const GuideTopic& rTopic : m_aProject.Topics())
        aResult.emplace_back(rTopic.aId, rTopic.aTitle);
    return aResult;
}

std::vector<std::pair<OUString, OUString>> GuidePanel::SnippetChoices() const
{
    std::vector<std::pair<OUString, OUString>> aResult;
    for (const GuideSnippet& rSnippet : m_aProject.Snippets())
        aResult.emplace_back(rSnippet.aId, rSnippet.aTitle);
    return aResult;
}

void GuidePanel::SaveSnippet(const OUString& rTitle, const OUString& rContent)
{
    m_aProject.AddSnippet(rTitle, rContent);
    MarkModified();
    NotifyChanged();
}

void GuidePanel::InsertSnippet(const OUString& rId)
{
    if (!m_xEditor)
        return;
    const GuideSnippet* pSnippet = m_aProject.FindSnippet(rId);
    if (!pSnippet)
        return;
    m_xEditor->InsertPlainText(pSnippet->aContent);
    MarkModified();
    NotifyFormatChanged();
    FocusEditor();
}

void GuidePanel::DeleteSnippet(const OUString& rId)
{
    m_aProject.RemoveSnippet(rId);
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

std::map<OUString, OUString>
    GuidePanel::RenderExportBodies(const std::vector<const GuideTopic*>& rOrder,
                                   ExportFormat eFormat, bool& rOk)
{
    rOk = false;
    std::map<OUString, OUString> aBodies;
    if (!m_xEditor)
        return aBodies;
    const auto aResolver = TopicLinkResolver(eFormat);
    const OUString aSavedId = m_sCurrentId;
    m_bSyncing = true;
    for (const GuideTopic* pTopic : rOrder)
    {
        m_xEditor->LoadMarkdown(ExpandTemplateText(pTopic->aContent, m_aProject, *pTopic));
        aBodies[pTopic->aId] = m_xEditor->ToHtml(aResolver);
    }
    if (!aSavedId.isEmpty())
        if (const GuideTopic* pTopic = m_aProject.Find(aSavedId))
            m_xEditor->LoadMarkdown(pTopic->aContent);
    m_bSyncing = false;
    NotifyFormatChanged();
    rOk = true;
    return aBodies;
}

bool GuidePanel::ExportProject(const OUString& rOutputUrl, const ExportOptions& rOptions,
                               OUString& rError)
{
    if (m_aProject.Topics().empty())
    {
        rError = u"The project has no topics"_ustr;
        return false;
    }
    if (!m_xEditor)
    {
        rError = u"Cannot export the project"_ustr;
        return false;
    }
    CommitCurrentTopic();
    std::vector<const GuideTopic*> aOrder;
    std::set<OUString> aIncluded;
    if (!CollectExportTopics(m_aProject, rOptions.aIncluded, aOrder, aIncluded, rError))
        return false;
    std::map<OUString, OUString> aBodies;
    if (rOptions.eFormat != ExportFormat::Markdown)
    {
        bool bOk = false;
        aBodies = RenderExportBodies(aOrder, rOptions.eFormat, bOk);
        if (!bOk)
        {
            rError = u"Cannot export the project"_ustr;
            return false;
        }
    }
    ExportContext aContext{ m_aProject, aOrder, aIncluded, aBodies };
    switch (rOptions.eFormat)
    {
        case ExportFormat::HtmlMulti:
            return ExportHtmlFiles(aContext, rOutputUrl, false, rError);
        case ExportFormat::HtmlSingle:
            return ExportHtmlFiles(aContext, rOutputUrl, true, rError);
        case ExportFormat::Markdown:
            return ExportMarkdownFile(aContext, rOutputUrl, rError);
        case ExportFormat::Epub:
            return ExportEpubFile(aContext, rOutputUrl, rError);
        case ExportFormat::Pdf:
        case ExportFormat::Odt:
        case ExportFormat::Docx:
            return ExportDocumentFile(aContext, rOutputUrl, rOptions.eFormat, rError);
        case ExportFormat::QtHelp:
            return ExportQtHelpFile(aContext, rOutputUrl, rError);
    }
    rError = u"Cannot export the project"_ustr;
    return false;
}

bool GuidePanel::PrintProject(bool bCurrentTopic, OUString& rError)
{
    if (m_aProject.Topics().empty())
    {
        rError = u"The project has no topics"_ustr;
        return false;
    }
    if (!m_xEditor)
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
        aSelected = DefaultExportSelection(m_aProject);
    std::vector<const GuideTopic*> aOrder;
    std::set<OUString> aIncluded;
    if (!CollectExportTopics(m_aProject, aSelected, aOrder, aIncluded, rError))
        return false;
    bool bOk = false;
    std::map<OUString, OUString> aBodies = RenderExportBodies(aOrder, ExportFormat::Pdf, bOk);
    if (!bOk)
    {
        rError = u"Cannot print the project"_ustr;
        return false;
    }
    ExportContext aContext{ m_aProject, aOrder, aIncluded, aBodies };
    return PrintDocument(aContext, rError);
}

IMPL_LINK_NOARG(GuidePanel, TitleChangedHdl, weld::TextWidget&, void)
{
    if (m_bSyncing || !m_xTitle)
        return;
    GuideTopic* pTopic = m_aProject.Find(m_sCurrentId);
    if (!pTopic)
        return;
    pTopic->aTitle = m_xTitle->get_text();
    NotifyTopicTitleChanged(m_sCurrentId, pTopic->aTitle);
    MarkModified();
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
    if (m_bSyncing || !m_aProject.IsModified() || m_aProject.Url().isEmpty())
        return;
    if (SaveProject(m_aProject.Url()))
        Say(u"Autosaved"_ustr);
}

}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
