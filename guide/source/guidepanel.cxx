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
namespace
{
bool WriteBytesFile(const OUString& rUrl, const OString& rBytes)
{
    const sal_Int32 nSlash = rUrl.lastIndexOf('/');
    if (nSlash > 0)
        osl::Directory::createPath(rUrl.copy(0, nSlash));
    osl::File aFile(rUrl);
    if (aFile.open(osl_File_OpenFlag_Write | osl_File_OpenFlag_Create | osl_File_OpenFlag_NoExcl
                   | osl_File_OpenFlag_Trunc)
        != osl::FileBase::E_None)
        return false;
    sal_Int32 nTotal = 0;
    osl::FileBase::RC eRC = osl::FileBase::E_None;
    while (nTotal < rBytes.getLength())
    {
        sal_uInt64 nWritten = 0;
        eRC = aFile.write(rBytes.getStr() + nTotal, rBytes.getLength() - nTotal, nWritten);
        if (eRC != osl::FileBase::E_None || nWritten == 0)
            break;
        nTotal += static_cast<sal_Int32>(nWritten);
    }
    aFile.close();
    return eRC == osl::FileBase::E_None && nTotal == rBytes.getLength();
}

bool WriteUtf8File(const OUString& rUrl, const OUString& rText)
{
    return WriteBytesFile(rUrl, OUStringToOString(rText, RTL_TEXTENCODING_UTF8));
}

OUString EscapeHtmlText(const OUString& rText)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
        {
            case u'&': aOut.append("&amp;"); break;
            case u'<': aOut.append("&lt;"); break;
            case u'>': aOut.append("&gt;"); break;
            case u'"': aOut.append("&quot;"); break;
            default: aOut.append(c); break;
        }
    }
    return aOut.makeStringAndClear();
}

OUString SafeFileName(const OUString& rId)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rId.getLength(); ++i)
    {
        const sal_Unicode c = rId[i];
        if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')
            || c == u'-' || c == u'_')
            aOut.append(c);
        else
            aOut.append(u'_');
    }
    if (aOut.isEmpty())
        return u"topic"_ustr;
    return aOut.makeStringAndClear();
}

OUString ResolveExportLink(const OUString& rUrl)
{
    if (!rUrl.startsWith(u"topic:"))
        return rUrl;
    const OUString aRest = rUrl.copy(6);
    const sal_Int32 nHash = aRest.indexOf(u'#');
    const OUString aId = nHash >= 0 ? aRest.copy(0, nHash) : aRest;
    const OUString aAnchor = nHash >= 0 ? aRest.copy(nHash + 1) : OUString();
    OUString aResult = SafeFileName(aId) + u".html"_ustr;
    if (!aAnchor.isEmpty())
        aResult += u"#"_ustr + aAnchor;
    return aResult;
}

OUString PageFor(const OUString& rTitle, const OUString& rToc, const OUString& rBody)
{
    return u"<!DOCTYPE html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">"_ustr
           + u"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"_ustr
           + u"<title>"_ustr + EscapeHtmlText(rTitle) + u"</title>"_ustr
           + u"<link rel=\"stylesheet\" href=\"style.css\"></head><body>"_ustr
           + u"<nav class=\"toc\"><h2>"_ustr + EscapeHtmlText(rTitle) + u"</h2>"_ustr + rToc
           + u"</nav><main class=\"content\">"_ustr + rBody + u"</main></body></html>\n"_ustr;
}
}

GuidePanel::GuidePanel(vcl::Window* pParent)
    : InterimItemWindow(pParent, u"guide/ui/guidepanel.ui"_ustr, u"GuidePanelRoot"_ustr)
    , m_xTree(m_xBuilder->weld_tree_view(u"topic_tree"_ustr))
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

    if (m_xTree)
    {
        m_xTree->connect_selection_changed(LINK(this, GuidePanel, SelectionChangedHdl));
        m_xTree->set_column_fixed_widths({ 230 });
    }
    if (m_xTitle)
        m_xTitle->connect_changed(LINK(this, GuidePanel, TitleChangedHdl));

    RebuildTree();
    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
    UpdateEditorScrollBar();
}

GuidePanel::~GuidePanel() { disposeOnce(); }

void GuidePanel::dispose()
{
    if (m_xEditor)
    {
        m_xEditor->SetChangeHdl(nullptr);
        m_xEditor->SetFindKeyHdl(nullptr);
        m_xEditor->SetScrollChangeHdl(nullptr);
    }
    m_xEditorScroll.reset();
    m_xEditWeld.reset();
    m_xEditor.reset();
    m_xTree.reset();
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

void GuidePanel::RebuildTree()
{
    if (!m_xTree)
        return;
    m_bSyncing = true;
    m_xTree->freeze();
    m_xTree->clear();
    m_aIters.clear();

    std::set<OUString> aKnown;
    for (const GuideTopic& rTopic : m_aProject.Topics())
        aKnown.insert(rTopic.aId);
    std::set<OUString> aAdded;

    std::function<void(const OUString&, const weld::TreeIter*)> addLevel
        = [&](const OUString& rParent, const weld::TreeIter* pParent)
    {
        for (const GuideTopic& rTopic : m_aProject.Topics())
        {
            if (aAdded.count(rTopic.aId))
                continue;
            const OUString aParent = aKnown.count(rTopic.aParent) ? rTopic.aParent : OUString();
            if (aParent != rParent)
                continue;
            auto xIter = m_xTree->make_iterator();
            m_xTree->insert(pParent, -1, &rTopic.aTitle, &rTopic.aId, nullptr, nullptr, false,
                            xIter.get());
            m_aIters[rTopic.aId] = std::move(xIter);
            aAdded.insert(rTopic.aId);
            addLevel(rTopic.aId, m_aIters[rTopic.aId].get());
        }
    };
    addLevel(OUString(), nullptr);

    m_xTree->thaw();
    for (const auto& [rId, pIter] : m_aIters)
        m_xTree->expand_row(*pIter);
    m_bSyncing = false;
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
    if (m_xTree)
        if (auto it = m_aIters.find(rId); it != m_aIters.end())
            m_xTree->select(*it->second);
    m_bSyncing = false;
    NotifyFormatChanged();
    UpdateEditorScrollBar();
}

void GuidePanel::NewProject()
{
    m_aProject.Reset();
    m_sCurrentId.clear();
    RebuildTree();
    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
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
    RebuildTree();
    if (!m_aProject.Topics().empty())
        ShowTopic(m_aProject.Topics().front().aId);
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

void GuidePanel::AddTopic(bool bChild)
{
    CommitCurrentTopic();
    GuideTopic aTopic;
    aTopic.aId = m_aProject.NewId();
    aTopic.aTitle = u"Topic "_ustr + OUString::number(m_aProject.Topics().size() + 1);
    aTopic.aParent = bChild ? m_sCurrentId : OUString();
    m_aProject.Topics().push_back(std::move(aTopic));
    const OUString aId = m_aProject.Topics().back().aId;
    RebuildTree();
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
    RebuildTree();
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

bool GuidePanel::ExportHtml(const OUString& rIndexUrl, OUString& rError)
{
    if (m_aProject.Topics().empty())
    {
        rError = u"The project has no topics"_ustr;
        return false;
    }
    CommitCurrentTopic();
    const sal_Int32 nSlash = rIndexUrl.lastIndexOf('/');
    const OUString aDir = nSlash > 0 ? rIndexUrl.copy(0, nSlash) : OUString();
    if (!aDir.isEmpty())
        osl::Directory::createPath(aDir);

    std::set<OUString> aKnown;
    for (const GuideTopic& rTopic : m_aProject.Topics())
        aKnown.insert(rTopic.aId);

    std::function<void(const OUString&, OUString&)> tocLevel
        = [&](const OUString& rParent, OUString& rOut)
    {
        rOut += u"<ul>"_ustr;
        for (const GuideTopic& rTopic : m_aProject.Topics())
        {
            const OUString aParent = aKnown.count(rTopic.aParent) ? rTopic.aParent : OUString();
            if (aParent != rParent)
                continue;
            rOut += u"<li><a href=\""_ustr + SafeFileName(rTopic.aId) + u".html\">"_ustr
                    + EscapeHtmlText(rTopic.aTitle) + u"</a>"_ustr;
            tocLevel(rTopic.aId, rOut);
            rOut += u"</li>"_ustr;
        }
        rOut += u"</ul>"_ustr;
    };
    OUString aToc;
    tocLevel(OUString(), aToc);

    const OUString aStyle
        = u"body{margin:0;font-family:sans-serif;display:flex;min-height:100vh;color:#222;}"
          "nav.toc{width:240px;padding:16px;background:#f4f4f4;border-right:1px solid #ddd;}"
          "nav.toc ul{list-style:none;padding-left:16px;}"
          "nav.toc a{text-decoration:none;color:#1a4f8b;}"
          "main.content{padding:24px 32px;max-width:860px;line-height:1.5;}"
          "h1,h2,h3{color:#1a4f8b;line-height:1.25;margin:0;font-family:sans-serif;}"
          "h1{font-size:24pt;}"
          "h2{font-size:18pt;}"
          "h3{font-size:14pt;}"
          "p{margin:0;}"
          "blockquote{margin-left:0;margin-right:0;padding-left:8pt;border-left:3px solid #ddd;color:#555;}"
          "pre{margin:0;font-family:'Liberation Mono','DejaVu Sans Mono',monospace;"
          "font-size:11pt;background:#f6f8fa;padding:8pt 12pt;white-space:pre-wrap;}"
          "hr{border:none;border-top:1px solid #bbb;margin:12pt 0;}"
          "figure{margin:8pt 0;}"
          "figcaption{font-size:9pt;color:#555;margin-top:2pt;}"
          "ul,ol{margin-top:0;margin-bottom:0;padding-left:24pt;}"
          "li{margin:0;}"_ustr;
    if (!WriteUtf8File(aDir + u"/style.css"_ustr, aStyle))
    {
        rError = u"Cannot write the HTML output"_ustr;
        return false;
    }

    const OUString aSavedId = m_sCurrentId;
    m_bSyncing = true;
    bool bOk = true;
    for (const GuideTopic& rTopic : m_aProject.Topics())
    {
        if (!m_xEditor)
        {
            bOk = false;
            break;
        }
        m_xEditor->LoadMarkdown(rTopic.aContent);
        const OUString aBody = m_xEditor->ToHtml(&ResolveExportLink);
        const OUString aUrl = aDir + u"/"_ustr + SafeFileName(rTopic.aId) + u".html"_ustr;
        if (!WriteUtf8File(aUrl, PageFor(rTopic.aTitle, aToc, aBody)))
        {
            bOk = false;
            break;
        }
    }
    if (m_xEditor && !aSavedId.isEmpty())
        if (const GuideTopic* pTopic = m_aProject.Find(aSavedId))
            m_xEditor->LoadMarkdown(pTopic->aContent);
    m_bSyncing = false;
    NotifyFormatChanged();

    if (!bOk)
    {
        rError = u"Cannot write the HTML output"_ustr;
        return false;
    }
    for (const auto& [rName, rData] : m_aProject.Assets())
    {
        if (!WriteBytesFile(aDir + u"/"_ustr + rName, rData))
        {
            rError = u"Cannot write the HTML output"_ustr;
            return false;
        }
    }
    OUString aIndexBody = u"<h1>"_ustr + EscapeHtmlText(m_aProject.DisplayName())
                          + u"</h1>"_ustr + u"<p>Published by LibreStudio Guide.</p>"_ustr;
    if (!WriteUtf8File(rIndexUrl, PageFor(m_aProject.DisplayName(), aToc, aIndexBody)))
    {
        rError = u"Cannot write the HTML index"_ustr;
        return false;
    }
    return true;
}

IMPL_LINK_NOARG(GuidePanel, SelectionChangedHdl, weld::ItemView&, void)
{
    if (m_bSyncing || !m_xTree)
        return;
    const OUString aId = m_xTree->get_selected_id();
    if (aId.isEmpty() || aId == m_sCurrentId)
        return;
    CommitCurrentTopic();
    ShowTopic(aId);
}

IMPL_LINK_NOARG(GuidePanel, TitleChangedHdl, weld::TextWidget&, void)
{
    if (m_bSyncing || !m_xTitle)
        return;
    GuideTopic* pTopic = m_aProject.Find(m_sCurrentId);
    if (!pTopic)
        return;
    pTopic->aTitle = m_xTitle->get_text();
    if (m_xTree)
        if (auto it = m_aIters.find(m_sCurrentId); it != m_aIters.end())
            m_xTree->set_text(*it->second, pTopic->aTitle, 0);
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


}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
