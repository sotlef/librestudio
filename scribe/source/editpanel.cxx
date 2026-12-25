/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "editpanel.hxx"

#include "languages.hxx"
#include "store.hxx"

#include "editor/codeeditview.hxx"
#include "settings.hxx"
#include "uibridge.hxx"

#include <com/sun/star/code/document/DocumentState.hpp>
#include <com/sun/star/code/document/XDocument.hpp>
#include <com/sun/star/code/document/XDocumentManager.hpp>
#include <com/sun/star/code/document/XTextDocument.hpp>
#include <com/sun/star/code/document/theDocumentManager.hpp>
#include <com/sun/star/code/semantic/XSemanticTokenListener.hpp>
#include <com/sun/star/code/semantic/theSemanticTokenController.hpp>
// The desktop's own "open this with whatever the system keeps folders open
// with", which is what Tools > Open Containing Folder asks.
#include <com/sun/star/system/SystemShellExecute.hpp>
#include <com/sun/star/system/SystemShellExecuteFlags.hpp>
#include <comphelper/processfactory.hxx>
#include <osl/file.hxx>
#include <rtl/uri.hxx>
#include <sal/log.hxx>
#include <sfx2/viewfrm.hxx>
#include <vcl/svapp.hxx>
#include <vcl/unohelp2.hxx>
#include <vcl/vclenum.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Container.hxx>
#include <vcl/weld/MessageDialog.hxx>

#include <algorithm>

// Not "using namespace css": this file needs both namespaces called code -- the
// editor and settings of ::code, and the documents of
// com::sun::star::code::document -- and a using-directive makes the name itself
// ambiguous.  Same alias code/source/codeviewshell.cxx uses.
namespace uno = css::uno;

namespace scribe
{
namespace
{
// The window dialogs are parented to -- the office frame the shell built, the
// same way "Code" parents its own (code/source/workbench.cxx's DialogParent).
weld::Window* DialogParent()
{
    SfxViewFrame* pFrame = SfxViewFrame::Current();
    return pFrame ? pFrame->GetFrameWeld() : nullptr;
}

uno::Reference<css::code::document::XDocumentManager> Manager()
{
    try
    {
        return css::code::document::theDocumentManager::get(comphelper::getProcessComponentContext());
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "no document manager: " << rException.Message);
        return {};
    }
}

// The Window menu's two questions, in the plain form its library can hold.  That
// menu is a component the service manager loads by name, so it can read a function
// pointer and the object it belongs to but not name EditorPanel (appstate.hxx).
std::vector<TabEntry> ListTabsOf(void* pPanel)
{
    return static_cast<EditorPanel*>(pPanel)->MenuTabs();
}

void ShowTabOf(void* pPanel, const OUString& rUrl)
{
    static_cast<EditorPanel*>(pPanel)->ShowTab(rUrl);
}

code::CodeEditView::FindOptions ToEditorFindOptions(const FindOptions& rOptions)
{
    code::CodeEditView::FindOptions aOptions;
    aOptions.bMatchCase = rOptions.bMatchCase;
    aOptions.bWholeWord = rOptions.bWholeWord;
    switch (rOptions.eMode)
    {
        case FindMode::Normal:
            aOptions.eMode = code::CodeEditView::SearchMode::Normal;
            break;
        case FindMode::Extended:
            aOptions.eMode = code::CodeEditView::SearchMode::Extended;
            break;
        case FindMode::Regex:
            aOptions.eMode = code::CodeEditView::SearchMode::Regex;
            break;
    }
    aOptions.bWrapAround = rOptions.bWrapAround;
    return aOptions;
}

FindStatus ToFindStatus(code::CodeEditView::SearchStatus eStatus)
{
    using Status = code::CodeEditView::SearchStatus;
    switch (eStatus)
    {
        case Status::Found:
            return FindStatus::Found;
        case Status::NotFound:
            return FindStatus::NotFound;
        case Status::Empty:
            return FindStatus::Empty;
        case Status::InvalidPattern:
            return FindStatus::InvalidPattern;
        case Status::InvalidReplacement:
            return FindStatus::InvalidReplacement;
        case Status::ReadOnly:
            return FindStatus::ReadOnly;
    }
    return FindStatus::NotFound;
}
}

EditorPanel::EditorPanel(vcl::Window* pParent)
    : InterimItemWindow(pParent, u"scribe/ui/editormdi.ui"_ustr, u"EditorMDI"_ustr)
{
    mxMDI = m_xBuilder->weld_mdi(u"EditorMDI"_ustr);
    // Only gtk3 and Qt implement weld::MDI (see TODO.md); Scribe runs on one of
    // them wherever it runs, but without a tab strip there is nothing this class
    // can do, so every method below guards the pointer rather than assume it.
    if (!mxMDI)
        return;

    // This window's tabs are the ones the Window menu is allowed to ask about,
    // until this window goes (dispose takes the answer back).
    maTabAccess = { this, &ListTabsOf, &ShowTabOf };
    scribe::SetTabAccess(&maTabAccess);

    mxMDI->connect_document_close_request(LINK(this, EditorPanel, CloseRequestHdl));
    mxMDI->connect_current_document_changed(LINK(this, EditorPanel, CurrentDocumentHdl));

    // The tabs follow the documents, and the documents announce themselves from
    // whatever thread the change happened on; the notifier brings the work back
    // to the one that owns windows.
    mxNotifier = std::make_shared<code::UiNotifier>([this] { SyncWithDocuments(); });
    mxListener = new code::ServiceListener(mxNotifier);
    if (auto xManager = Manager())
        xManager->addDocumentListener(mxListener);
    // New colours arrive on their own, once the analysis has run; the notifier
    // brings that back here to Refresh the editors that show the document.
    try
    {
        css::code::semantic::theSemanticTokenController::get(
            comphelper::getProcessComponentContext())
            ->addSemanticTokenListener(uno::Reference<css::code::semantic::XSemanticTokenListener>(
                static_cast<css::code::semantic::XSemanticTokenListener*>(mxListener.get()),
                uno::UNO_QUERY));
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "the editor cannot follow the colouring: " << rException.Message);
    }
}

EditorPanel::~EditorPanel()
{
    disposeOnce();
}

void EditorPanel::dispose()
{
    // First of everything: from here the strip is gone, and a menu that answered
    // a moment later would be asked about freed contents.
    if (scribe::GetTabAccess() == &maTabAccess)
        scribe::SetTabAccess(nullptr);
    if (mxNotifier)
        mxNotifier->Detach();
    if (mxListener.is())
    {
        if (auto xManager = Manager())
            xManager->removeDocumentListener(mxListener);
        try
        {
            css::code::semantic::theSemanticTokenController::get(
                comphelper::getProcessComponentContext())
                ->removeSemanticTokenListener(
                    uno::Reference<css::code::semantic::XSemanticTokenListener>(
                        static_cast<css::code::semantic::XSemanticTokenListener*>(mxListener.get()),
                        uno::UNO_QUERY));
        }
        catch (const uno::Exception&)
        {
        }
    }
    maContents.clear(); // the editors first: they hold the weld widgets of the pages
    mxMDI.reset();
    InterimItemWindow::dispose();
}

OUString EditorPanel::DisplayName(const OUString& rUrl)
{
    return rtl::Uri::decode(rUrl.copy(rUrl.lastIndexOf('/') + 1), rtl_UriDecodeWithCharset,
                            RTL_TEXTENCODING_UTF8);
}

/* The icon the desktop itself gives this file, so a .cxx and a .json tell the
   user apart on a tab the way they already do in their file manager -- the
   toolkit asks its own desktop (shared-mime-info's globs for the extension, the
   system's icon theme for the drawing), so nothing here hardcodes a list of
   types that would start disagreeing with the machine.

   Two answers are not worth showing. A name with no extension at all, which is
   every new "New 1" tab until it is saved; and the desktop's shrug for anything
   it cannot identify -- asked from the name alone, an unknown extension is
   "binary data", which is not a thing Scribe edits and not what the user chose
   to do. Both get the plain-text icon: whatever the name claims, that is what
   the tab holds. */
OUString EditorPanel::TabIconOf(const OUString& rUrl) const
{
    OUString aIcon = m_xBuilder->get_file_type_icon_name(DisplayName(rUrl));
    if (aIcon.isEmpty() || aIcon == u"application-octet-stream"_ustr)
        aIcon = u"text-x-generic"_ustr;
    return aIcon;
}

int EditorPanel::TabOf(const OUString& rUrl) const
{
    for (const auto& [nDocId, rContent] : maContents)
        if (rContent.msUrl == rUrl)
            return nDocId;
    return -1;
}

EditorPanel::DocumentContent* EditorPanel::ContentOf(int nDocId)
{
    auto it = maContents.find(nDocId);
    return it == maContents.end() ? nullptr : &it->second;
}

EditorPanel::DocumentContent* EditorPanel::CurrentContent()
{
    return mxMDI ? ContentOf(mxMDI->get_current_document()) : nullptr;
}

const EditorPanel::DocumentContent* EditorPanel::Showing() const
{
    if (!mxMDI)
        return nullptr;
    const auto it = maContents.find(mxMDI->get_current_document());
    return it == maContents.end() ? nullptr : &it->second;
}

sal_Int32 EditorPanel::PositionOf(int nDocId) const
{
    if (!mxMDI)
        return -1;
    for (sal_Int32 i = 0; i < mxMDI->get_document_count(); ++i)
        if (mxMDI->get_document_id(i) == nDocId)
            return i;
    return -1;
}

uno::Reference<css::code::document::XTextDocument> EditorPanel::DocumentOf(const OUString& rUrl) const
{
    auto xManager = Manager();
    if (!xManager.is())
        return {};
    try
    {
        return uno::Reference<css::code::document::XTextDocument>(xManager->getDocument(rUrl),
                                                             uno::UNO_QUERY);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "cannot ask after " << rUrl << ": " << rException.Message);
        return {};
    }
}

OUString EditorPanel::TextOf(int nDocId) const
{
    const auto it = maContents.find(nDocId);
    return it == maContents.end() || !it->second.mxView ? OUString() : it->second.mxView->GetText();
}

sal_Int32 EditorPanel::FreeUntitledNumber() const
{
    for (sal_Int32 nNumber = 1; nNumber < 1000; ++nNumber)
        if (TabOf(UrlOfUntitled(nNumber)) == -1)
            return nNumber;
    return 1;
}

bool EditorPanel::IsUntitled(const OUString& rUrl) const
{
    const int nDocId = TabOf(rUrl);
    return nDocId != -1 && maContents.at(nDocId).bUntitled;
}

bool EditorPanel::IsDirty(const DocumentContent& rContent) const
{
    const auto xDocument = DocumentOf(rContent.msUrl);
    if (!xDocument.is())
        return false;
    if (rContent.bUntitled)
    {
        // An untitled tab's own file is written as the user types, so its
        // document is usually clean; the mark means something else here -- there
        // is no file the user chose for this text yet.
        try
        {
            return !xDocument->getText().isEmpty();
        }
        catch (const uno::Exception&)
        {
            return false;
        }
    }
    return xDocument->getState() == css::code::document::DocumentState_MODIFIED;
}

void EditorPanel::UpdateTabMark(int nDocId, const DocumentContent& rContent)
{
    if (!mxMDI)
        return;
    const bool bDot = code::Settings::GetVisual().nDirtyIndicator
                      == code::VisualSettings::Dot;
    // one mark at a time, the tab's own choice of them: a dot beside the name,
    // or a star at its end
    mxMDI->set_document_dirty(nDocId, IsDirty(rContent) && bDot);
    mxMDI->set_document_label(
        nDocId, rContent.msLabel
                    + (IsDirty(rContent) && !bDot ? u"*"_ustr : OUString()));
}

void EditorPanel::Tell(const OUString& rMessage) const
{
    if (m_aMessageHdl)
        m_aMessageHdl(rMessage);
}

sal_Int32 EditorPanel::AskAboutChanges(const OUString& rLabel, bool bUntitled)
{
    std::unique_ptr<weld::MessageDialog> xBox(Application::CreateMessageDialog(
        DialogParent(), VclMessageType::Question, VclButtonsType::NONE,
        "Save the changes to " + rLabel + " before closing?"));
    // An untitled document has no file to save *to*, so its first button is the
    // question that asks for one.
    xBox->add_button(bUntitled ? u"Save As…"_ustr : u"Save"_ustr, RET_YES);
    xBox->add_button(u"Close Without Saving"_ustr, RET_NO);
    xBox->add_button(u"Cancel"_ustr, RET_CANCEL);
    xBox->set_default_response(RET_YES);
    return xBox->run();
}

sal_Int32 EditorPanel::AskAboutDelete(const OUString& rLabel, const OUString& rUrl)
{
    std::unique_ptr<weld::MessageDialog> xBox(Application::CreateMessageDialog(
        DialogParent(), VclMessageType::Warning, VclButtonsType::NONE,
        "Delete " + rLabel + " from the disk?"));
    // Said plainly because it is what happens: nothing in Scribe takes a deleted file
    // back -- the snapshots hold what was typed, not what was thrown away.
    xBox->set_secondary_text(rUrl
                             + u"\nThe file is gone rather than moved to a trash folder, "
                               "and what you typed into the tab goes with it.");
    xBox->add_button(u"Delete"_ustr, RET_YES);
    xBox->add_button(u"Cancel"_ustr, RET_CANCEL);
    // Cancel is the answer to press by accident-proof default: Enter means "leave it
    // alone", which is the only choice here that cannot lose anything.
    xBox->set_default_response(RET_CANCEL);
    return xBox->run();
}

bool EditorPanel::OpenTabFor(const OUString& rUrl, const OUString& rLabel, sal_Int32 nPos,
                             bool bUntitled, bool bShow)
{
    if (!mxMDI)
        return false;

    if (const int nExisting = TabOf(rUrl); nExisting != -1)
    {
        if (bShow)
            mxMDI->set_current_document(nExisting);
        return true;
    }

    auto xDocument = DocumentOf(rUrl);
    if (!xDocument.is())
    {
        auto xManager = Manager();
        if (!xManager.is())
            return false;
        try
        {
            xDocument
                = uno::Reference<css::code::document::XTextDocument>(xManager->openDocument(rUrl),
                                                                uno::UNO_QUERY);
        }
        catch (const uno::Exception& rException)
        {
            Tell(u"Cannot open " + DisplayName(rUrl) + u": " + rException.Message);
            return false;
        }
    }
    if (!xDocument.is())
        return false;

    // The icon belongs to the name the tab shows, so it is asked here and not
    // kept: a rename (Save As closes this tab and opens the new one in its
    // place) re-asks it along with the name.
    const OUString aIcon = TabIconOf(rUrl);
    const int nDocId = mxMDI->insert_document(nPos, rLabel, &aIcon);
    weld::Container* pPage = mxMDI->get_document_page(nDocId);
    if (!pPage)
    {
        mxMDI->close_document(nDocId);
        return false;
    }

    DocumentContent aContent;
    aContent.mxBuilder
        = Application::CreateBuilder(pPage, u"scribe/ui/editordocumentcontent.ui"_ustr);
    aContent.mxRoot = aContent.mxBuilder->weld_container(u"EditorDocumentRoot"_ustr);
    aContent.mxView = std::make_unique<code::CodeEditView>(*aContent.mxBuilder, xDocument);
    // No breakpoint area.  The strip in front of the line numbers is where Code
    // sets breakpoints, by a click and by F9, and it shares them with the Debug
    // panel through the debug manager -- neither of which Scribe has.  Left on, it
    // would be a column that answers a click with a dot nothing can run and a key
    // spent on a list nobody here reads, so the editor draws no strip, takes no
    // click in its place and leaves F9 alone.  Code leaves the choice at its default.
    aContent.mxView->SetBreakpointArea(false);
    // The mark that begins a line comment.  The editor has no language table of its
    // own and would otherwise go by the file name, which knows nothing about SQL
    // ("--") or INI (";") -- see ToggleComment in code/source/editor/codeeditview.cxx.
    aContent.mxView->SetLineCommentMarks(LineCommentMarksOf(rUrl, OUString()));
    // Folding: Scribe shows the fold strip and answers the Edit > Folding commands;
    // the editor's fold detection also skips braces inside comments and strings,
    // using the marks set just above.
    aContent.mxView->SetFoldingEnabled(true);
    // Whatever moved the caret, changed the text or the zoom, the status bar asks
    // the tab again and the session takes note.
    aContent.mxView->SetStatusHandler([this] {
        if (m_aChangedHdl)
            m_aChangedHdl();
    });
    aContent.mxView->SetViewChangedHandler([this] {
        if (m_aChangedHdl)
            m_aChangedHdl();
    });
    aContent.mxView->SetZoomHandler([this](int) {
        if (m_aChangedHdl)
            m_aChangedHdl();
    });
    aContent.msUrl = rUrl;
    aContent.msLabel = rLabel;
    aContent.bUntitled = bUntitled;
    maContents[nDocId] = std::move(aContent);
    UpdateTabMark(nDocId, maContents[nDocId]);

    if (bShow)
        mxMDI->set_current_document(nDocId);
    if (m_aChangedHdl)
        m_aChangedHdl();
    return true;
}

bool EditorPanel::ShowDocument(const OUString& rUrl)
{
    return OpenTabFor(rUrl, DisplayName(rUrl), -1, IsUntitledUrl(rUrl), true);
}

bool EditorPanel::NewUntitled()
{
    const OUString aUrl = UrlOfUntitled(FreeUntitledNumber());
    if (aUrl.isEmpty())
    {
        Tell(u"Nowhere in the profile to keep a new document — check the user installation."_ustr);
        return false;
    }
    // The document is a file of ours from the moment it exists: that is what
    // makes it safe to make one, and what leaves a reboot from costing the user
    // anything they typed into it.
    if (!EnsureScratchFile(aUrl))
    {
        Tell(u"Cannot create the file a new document keeps its text in."_ustr);
        return false;
    }
    return OpenTabFor(aUrl, UntitledName(UntitledNumberOf(aUrl)), -1, true, true);
}

bool EditorPanel::SaveOneDocument(int nDocId)
{
    const auto it = maContents.find(nDocId);
    if (it == maContents.end())
        return false;
    const OUString aUrl = it->second.msUrl;

    if (it->second.bUntitled)
    {
        // To save an untitled document the user has to say where it goes; from
        // there on it is Save As, the same move whether the name came from the
        // command or from this question.
        const OUString aNewUrl = m_aAskForNameHdl ? m_aAskForNameHdl() : OUString();
        return !aNewUrl.isEmpty() && SaveAsFor(nDocId, aNewUrl);
    }

    const auto xDocument = DocumentOf(aUrl);
    if (!xDocument.is())
        return false;
    try
    {
        if (xDocument->getState() == css::code::document::DocumentState_MODIFIED)
            xDocument->save();
        return true;
    }
    catch (const uno::Exception& rException)
    {
        Tell(u"Cannot save " + DisplayName(aUrl) + u": " + rException.Message);
        return false;
    }
}

bool EditorPanel::SaveCurrentDocument()
{
    if (!mxMDI)
        return false;
    const int nDocId = mxMDI->get_current_document();
    if (nDocId < 0 || !ContentOf(nDocId))
        return false;
    return SaveOneDocument(nDocId);
}

bool EditorPanel::SaveAsFor(int nDocId, const OUString& rUrl)
{
    if (rUrl.isEmpty() || !mxMDI)
        return false;
    const auto it = maContents.find(nDocId);
    if (it == maContents.end())
        return false;
    if (TabOf(rUrl) != -1 && TabOf(rUrl) != nDocId)
    {
        Tell(u"That file is already open in another tab."_ustr);
        return false;
    }
    // What the tab is, asked while its document is still open: the new file has to
    // hold the same bytes, and the tab has to go on meaning the same thing.  An
    // untitled one answers UTF-8, which is what its scratch file always was.
    OUString aEncoding;
    OUString aMimeType;
    if (const auto xOld = DocumentOf(it->second.msUrl))
    {
        try
        {
            aEncoding = xOld->getEncoding();
            aMimeType = xOld->getForcedMimeType();
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("scribe", "cannot ask what " << it->second.msUrl
                                                  << " is: " << rException.Message);
        }
    }

    const OUString aText = TextOf(nDocId);
    if (!WriteTextFile(rUrl, aText, aEncoding))
    {
        Tell(u"Cannot write " + DisplayName(rUrl));
        return false;
    }

    // The tab the user was looking at, in the same place in the strip, on the
    // new file now -- which is what Save As has always meant here.
    const code::CodeEditView::ViewState aState
        = it->second.mxView ? it->second.mxView->GetViewState() : code::CodeEditView::ViewState();
    const int nZoom = it->second.mxView ? it->second.mxView->GetZoom() : 100;
    const sal_Int32 nPosition = PositionOf(nDocId);
    const OUString aOldUrl = it->second.msUrl;
    const bool bOldUntitled = it->second.bUntitled;

    maContents.erase(it);
    mxMDI->close_document(nDocId);
    if (auto xManager = Manager())
        xManager->closeDocument(aOldUrl, true);
    if (bOldUntitled)
        RemoveFile(aOldUrl); // the scratch file of a document that now has a real one

    if (!OpenTabFor(rUrl, DisplayName(rUrl), nPosition, false, true))
    {
        Tell(u"Cannot go back to what was just written: " + DisplayName(rUrl));
        return false;
    }
    // The new document read the file that was just written and judged its own
    // language by its new name; both were the old tab's answers to give, and the
    // name the user just chose is not evidence about either.
    ApplyIdentity(rUrl, aEncoding, aMimeType);
    if (DocumentContent* pNew = ContentOf(TabOf(rUrl)); pNew && pNew->mxView)
    {
        pNew->mxView->SetViewState(aState);
        pNew->mxView->SetZoom(nZoom);
    }
    NoteRecentFile(rUrl);
    Tell(u"Saved as " + DisplayName(rUrl));
    return true;
}

bool EditorPanel::SaveCurrentDocumentAs(const OUString& rUrl)
{
    if (!mxMDI)
        return false;
    const int nDocId = mxMDI->get_current_document();
    if (nDocId < 0)
        return false;
    return SaveAsFor(nDocId, rUrl);
}

bool EditorPanel::SaveDocument(const OUString& rUrl)
{
    const int nDocId = TabOf(rUrl);
    if (nDocId == -1)
        return false;
    // The same save File > Save does, because it is the same question: an
    // untitled tab has to be named by the user before anything is written, and a
    // tab whose document is clean has nothing to write.
    return SaveOneDocument(nDocId);
}

sal_Int32 EditorPanel::SaveAllDocuments()
{
    std::vector<int> aIds;
    for (const auto& [nDocId, rContent] : maContents)
        aIds.push_back(nDocId);

    sal_Int32 nSaved = 0;
    sal_Int32 nNameless = 0;
    for (int nDocId : aIds)
    {
        const auto it = maContents.find(nDocId);
        if (it == maContents.end())
            continue;
        if (it->second.bUntitled)
        {
            if (!TextOf(nDocId).isEmpty())
                ++nNameless;
            continue; // each of these needs the user to name it
        }
        const auto xDocument = DocumentOf(it->second.msUrl);
        if (!xDocument.is())
            continue;
        try
        {
            if (xDocument->getState() == css::code::document::DocumentState_MODIFIED)
            {
                xDocument->save();
                ++nSaved;
            }
        }
        catch (const uno::Exception& rException)
        {
            Tell(u"Cannot save " + DisplayName(it->second.msUrl) + u": " + rException.Message);
            return -1;
        }
    }
    if (nNameless > 0)
        Tell(OUString::number(nNameless)
             + (nNameless == 1 ? u" tab has no file to save to yet"_ustr
                               : u" tabs have no file to save to yet"_ustr));
    return nSaved;
}

bool EditorPanel::ReloadCurrentDocument()
{
    DocumentContent* pContent = CurrentContent();
    if (!pContent)
        return false;
    if (pContent->bUntitled)
    {
        Tell(u"A new document has no file to read again from."_ustr);
        return false;
    }
    const auto xDocument = DocumentOf(pContent->msUrl);
    if (!xDocument.is())
        return false;
    try
    {
        xDocument->reload();
        return true;
    }
    catch (const uno::Exception& rException)
    {
        Tell(u"Cannot read " + DisplayName(pContent->msUrl) + u" again: " + rException.Message);
        return false;
    }
}

bool EditorPanel::ReopenCurrentAs(const OUString& rEncoding)
{
    DocumentContent* pContent = CurrentContent();
    if (!pContent)
        return false;
    if (pContent->bUntitled)
    {
        // A new document's bytes are the ones Scribe writes itself, which are
        // always UTF-8; there is nothing of the user's to read as something else.
        Tell(u"A new document has no file to read in another encoding."_ustr);
        return false;
    }
    const auto xDocument = DocumentOf(pContent->msUrl);
    if (!xDocument.is())
        return false;
    try
    {
        // The document tells everyone, as it does for a reload: the view reads
        // the text again, the highlighting starts over on it, and the session sees
        // the tab clean -- which is also what drops the snapshot of the text that
        // this threw away.
        xDocument->reloadAsEncoding(rEncoding);
        Tell(u"Read as "_ustr + rEncoding);
        return true;
    }
    catch (const uno::Exception& rException)
    {
        Tell(u"Cannot read " + DisplayName(pContent->msUrl) + u" again: " + rException.Message);
        return false;
    }
}

bool EditorPanel::ConvertCurrentTo(const OUString& rEncoding)
{
    DocumentContent* pContent = CurrentContent();
    if (!pContent)
        return false;
    const auto xDocument = DocumentOf(pContent->msUrl);
    if (!xDocument.is())
        return false;
    try
    {
        // The document keeps the text and remembers what to write it in; it is the
        // one that tells the bar and the session, exactly as it does when the
        // Encoding menu asks the same thing of the same document.
        xDocument->setEncoding(rEncoding);
        Tell(u"Converted to "_ustr + rEncoding);
        return true;
    }
    catch (const uno::Exception& rException)
    {
        Tell(u"Cannot write "_ustr + DisplayName(pContent->msUrl)
             + u" in another encoding: " + rException.Message);
        return false;
    }
}

bool EditorPanel::SetCurrentLanguage(const OUString& rMimeType)
{
    DocumentContent* pContent = CurrentContent();
    if (!pContent)
        return false;
    const auto xDocument = DocumentOf(pContent->msUrl);
    if (!xDocument.is())
        return false;
    try
    {
        // Nothing is said about it, because the bar's language field is the answer
        // and the highlighting follows the same notification -- which is how the
        // Syntax menu leaves it too.  Only a refusal needs a sentence, since a
        // field that went on naming the old language says nothing went wrong.
        xDocument->setForcedMimeType(rMimeType);
        // A language chosen by hand changes the colouring and the status bar; the
        // mark Ctrl+/ puts in follows the same answer, or the file chosen as SQL
        // would go on being commented with "//".
        pContent->mxView->SetLineCommentMarks(
            LineCommentMarksOf(pContent->msUrl, rMimeType));
        return true;
    }
    catch (const uno::Exception& rException)
    {
        Tell(u"Cannot read "_ustr + DisplayName(pContent->msUrl)
             + u" as that language: " + rException.Message);
        return false;
    }
}

OUString EditorPanel::CurrentLanguageChoice() const
{
    const DocumentContent* pContent = Showing();
    if (!pContent)
        return {};
    const auto xDocument = DocumentOf(pContent->msUrl);
    if (!xDocument.is())
        return {};

    OUString aForced;
    OUString aEffective;
    try
    {
        aForced = xDocument->getForcedMimeType();
        aEffective = xDocument->getMimeType(); // the chosen one, when there is one
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "the bar cannot ask the language: " << rException.Message);
        return {};
    }

    if (!aForced.isEmpty())
        return aForced;

    // What the name gave, and only while it gave something the table colours: any
    // other type is no language to mark, which leaves the mark on the row that
    // chooses nothing.  The whole list is asked rather than the rows' own first
    // types, so that a header file marks the same row here as in Syntax.
    if (aEffective.isEmpty())
        return {};
    const std::vector<OUString> aKnown = KnownMimeTypes();
    if (std::find(aKnown.begin(), aKnown.end(), aEffective) == aKnown.end())
        return {};
    return aEffective;
}

LineEndingKind EditorPanel::CurrentLineEnding() const
{
    const DocumentContent* pContent = Showing();
    if (!pContent || !pContent->mxView)
        return LineEndingKind::None;

    using LineEnding = code::CodeEditView::LineEnding;
    switch (pContent->mxView->GetStatus().eLineEnding)
    {
        case LineEnding::CRLF:
            return LineEndingKind::CRLF;
        case LineEnding::CR:
            return LineEndingKind::CR;
        case LineEnding::Mixed:
            return LineEndingKind::Mixed;
        case LineEnding::LF:
            return LineEndingKind::LF;
    }
    return LineEndingKind::None;
}

bool EditorPanel::ConvertCurrentLineEndings(LineEndingKind eTo)
{
    DocumentContent* pContent = CurrentContent();
    if (!pContent || !pContent->mxView)
        return false;

    using LineEnding = code::CodeEditView::LineEnding;
    LineEnding eEditor = LineEnding::Mixed;
    switch (eTo)
    {
        case LineEndingKind::LF:
            eEditor = LineEnding::LF;
            break;
        case LineEndingKind::CRLF:
            eEditor = LineEnding::CRLF;
            break;
        case LineEndingKind::CR:
            eEditor = LineEnding::CR;
            break;
        default:
            // None and Mixed are nothing to write; a menu row never asks for them
            return false;
    }

    // The editor rewrites the text through the document, so the dirty mark, the bar
    // and the session all move on their own -- the same path "Code" takes from its
    // editor's own line-end button (code/source/editor/editorbars.cxx), including
    // the focus back and the caret staying where the rewrite left it.
    pContent->mxView->ConvertLineEndings(eEditor);
    pContent->mxView->TakeFocus();
    return true;
}

bool EditorPanel::CloseTabOf(int nDocId, bool bAsk)
{
    if (!mxMDI)
        return false;
    const auto it = maContents.find(nDocId);
    if (it == maContents.end())
    {
        mxMDI->close_document(nDocId);
        return true;
    }

    if (bAsk && IsDirty(it->second))
    {
        switch (AskAboutChanges(it->second.msLabel, it->second.bUntitled))
        {
            case RET_YES:
                if (!SaveOneDocument(nDocId))
                    return false; // the tab stays; so does the text
                break;
            case RET_NO:
                break;
            default: // RET_CANCEL, and the window's own close button
                return false;
        }
    }

    const OUString aUrl = it->second.msUrl;
    const bool bUntitled = it->second.bUntitled;
    maContents.erase(it);
    mxMDI->close_document(nDocId);
    if (auto xManager = Manager())
        xManager->closeDocument(aUrl, true);
    if (bUntitled)
        RemoveFile(aUrl); // nothing of a thrown-away note is kept, by design
    else
        NoteClosedFile(aUrl); // File > Recent Files > Open Last Closed File
    if (m_aChangedHdl)
        m_aChangedHdl();
    return true;
}

bool EditorPanel::CloseCurrentTab()
{
    if (!mxMDI)
        return false;
    const int nDocId = mxMDI->get_current_document();
    if (nDocId < 0)
        return false;
    return CloseTabOf(nDocId, true);
}

bool EditorPanel::CloseTab(const OUString& rUrl)
{
    const int nDocId = TabOf(rUrl);
    if (nDocId == -1)
        return false;
    return CloseTabOf(nDocId, true);
}

void EditorPanel::CloseAllTabs()
{
    if (!mxMDI)
        return;
    std::vector<int> aIds;
    for (const auto& [nDocId, rContent] : maContents)
        aIds.push_back(nDocId);
    // no questions here: leaving the application is not something Scribe's user
    // is asked about, which is why the snapshots exist
    for (int nDocId : aIds)
        CloseTabOf(nDocId, false);
}

sal_Int32 EditorPanel::CloseAllButCurrent()
{
    if (!mxMDI)
        return 0;
    const int nCurrent = mxMDI->get_current_document();
    // The ids are taken first because closing a tab takes it out of the map the loop
    // would otherwise be walking.
    std::vector<int> aIds;
    for (const auto& [nDocId, rContent] : maContents)
        if (nDocId != nCurrent)
            aIds.push_back(nDocId);
    for (int nDocId : aIds)
    {
        if (!CloseTabOf(nDocId, true))
            break; // the user would not leave that tab: the rest of them are left too
    }
    return TabCount();
}

sal_Int32 EditorPanel::CloseAllSaved()
{
    if (!mxMDI)
        return 0;
    std::vector<int> aIds;
    for (const auto& [nDocId, rContent] : maContents)
        if (!IsDirty(rContent))
            aIds.push_back(nDocId);
    sal_Int32 nClosed = 0;
    for (int nDocId : aIds)
        if (CloseTabOf(nDocId, false))
            ++nClosed;
    return nClosed;
}

sal_Int32 EditorPanel::SavedTabCount() const
{
    sal_Int32 nCount = 0;
    for (const auto& [nDocId, rContent] : maContents)
        if (!IsDirty(rContent))
            ++nCount;
    return nCount;
}

bool EditorPanel::RenameCurrentDocument(const OUString& rNewUrl)
{
    if (!mxMDI || rNewUrl.isEmpty())
        return false;
    const auto it = maContents.find(mxMDI->get_current_document());
    if (it == maContents.end())
        return false;

    const OUString aOldUrl = it->second.msUrl;
    if (it->second.bUntitled || aOldUrl.isEmpty())
    {
        // A note has no file of the user's to give a new name to; File > Save As is
        // the command that gives it a file at all, and it says so on its own face.
        Tell(u"An untitled tab has no file to rename - save it first"_ustr);
        return false;
    }
    if (aOldUrl == rNewUrl)
        return false; // the user left the name the picker opened with
    if (TabOf(rNewUrl) != -1)
    {
        Tell(u"That file is already open in another tab."_ustr);
        return false;
    }

    // What the tab is, asked while its document is still open -- the same three
    // things SaveAsFor carries over, for the same reason: the reopened document reads
    // its bytes again and judges its language by the name it now has, and the name the
    // user just chose is no evidence about either.
    OUString aEncoding;
    OUString aMimeType;
    if (const auto xOld = DocumentOf(aOldUrl))
    {
        try
        {
            aEncoding = xOld->getEncoding();
            aMimeType = xOld->getForcedMimeType();
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("scribe", "cannot ask what " << aOldUrl << " is: " << rException.Message);
        }
    }

    // Unlike Save As, nothing is written.  The file keeps the bytes it had, so the one
    // thing that has to be carried by hand is what the user has not written down --
    // read now, while the tab is still here, and put back with the document's own text
    // setter, which is also what marks a tab as having unsaved changes (the session
    // puts a snapshot back through exactly this call, scribe/source/session.cxx).
    const bool bUnsaved = IsDirty(it->second);
    const OUString aText = bUnsaved ? TextOf(it->first) : OUString();
    const code::CodeEditView::ViewState aState
        = it->second.mxView ? it->second.mxView->GetViewState() : code::CodeEditView::ViewState();
    const int nZoom = it->second.mxView ? it->second.mxView->GetZoom() : 100;
    const sal_Int32 nPosition = PositionOf(it->first);

    if (!RenameFile(aOldUrl, rNewUrl))
    {
        Tell(u"Cannot rename " + DisplayName(aOldUrl));
        return false;
    }
    // The file moved: the list should follow it rather than keep a name that
    // would only fail to open the next time it is picked.
    RemoveRecentFile(aOldUrl);
    NoteRecentFile(rNewUrl);
    ForgetClosedFile(aOldUrl);

    const int nOldDocId = it->first;
    maContents.erase(it);
    mxMDI->close_document(nOldDocId);

    auto xManager = Manager();
    if (!xManager.is())
        return false;
    // The old document is dropped without being asked, and it is not a loss: its bytes
    // are on the disk under the new name, and what was not written goes back in below.
    xManager->closeDocument(aOldUrl, true);

    // The document first, its text second, the tab third -- the order the session
    // restores in, so that the editor reads a document that already holds what the
    // user left and the caret of the moved tab lands where it belongs first time.
    if (bUnsaved)
    {
        uno::Reference<css::code::document::XTextDocument> xNew;
        try
        {
            xNew = uno::Reference<css::code::document::XTextDocument>(
                xManager->openDocument(rNewUrl), uno::UNO_QUERY);
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("scribe", "the renamed file cannot be opened: "
                                   << rNewUrl << ": " << rException.Message);
        }
        if (!xNew.is())
        {
            // The file did change its name; what is lost is the editing that had not
            // been written.  Saying that out loud beats a tab that quietly looks saved.
            Tell(u"Renamed, but the file cannot be opened and what was not written is lost"_ustr);
            return false;
        }
        try
        {
            xNew->setText(aText);
        }
        catch (const uno::Exception& rException)
        {
            Tell(u"Renamed, but what was not written could not go back: " + rException.Message);
        }
    }

    if (!OpenTabFor(rNewUrl, DisplayName(rNewUrl), nPosition, false, true))
    {
        Tell(u"Cannot go back to the renamed file: " + DisplayName(rNewUrl));
        return false;
    }
    ApplyIdentity(rNewUrl, aEncoding, aMimeType);
    if (DocumentContent* pNew = ContentOf(TabOf(rNewUrl)); pNew && pNew->mxView)
    {
        pNew->mxView->SetViewState(aState);
        pNew->mxView->SetZoom(nZoom);
    }
    Tell(u"Renamed to " + DisplayName(rNewUrl));
    return true;
}

bool EditorPanel::DeleteCurrentDocument()
{
    if (!mxMDI)
        return false;
    const int nDocId = mxMDI->get_current_document();
    const auto it = maContents.find(nDocId);
    if (it == maContents.end())
        return false;
    const OUString aUrl = it->second.msUrl;
    if (it->second.bUntitled || aUrl.isEmpty())
    {
        // Closing an untitled tab already throws its scratch note away; there is no
        // file of the user's here to delete, and a menu row that deleted a scratch
        // file would say "Delete File" about something the user never named.
        Tell(u"An untitled tab has no file to delete - closing it throws the note away"_ustr);
        return false;
    }
    if (AskAboutDelete(it->second.msLabel, aUrl) != RET_YES)
        return false;
    // Nothing is asked on the way out: the question above covers the file and the text
    // together, and asking twice about one decision is how a user stops reading them.
    if (!CloseTabOf(nDocId, false))
        return false;
    if (osl::File::remove(aUrl) != osl::File::E_None)
    {
        Tell(u"Cannot delete " + DisplayName(aUrl));
        return false;
    }
    RemoveRecentFile(aUrl);
    ForgetClosedFile(aUrl);
    Tell(u"Deleted " + DisplayName(aUrl));
    return true;
}

bool EditorPanel::ShowPosition(sal_Int32 nLine, sal_Int32 nColumn)
{
    DocumentContent* pContent = CurrentContent();
    if (!pContent || !pContent->mxView)
        return false;
    pContent->mxView->ShowPosition(nLine, nColumn);
    return true;
}

bool EditorPanel::ShowAdjacentTab(bool bForward)
{
    if (!mxMDI || mxMDI->get_document_count() < 2)
        return false;
    const sal_Int32 nCount = mxMDI->get_document_count();
    sal_Int32 nPosition = 0;
    for (sal_Int32 i = 0; i < nCount; ++i)
        if (mxMDI->get_document_id(i) == mxMDI->get_current_document())
            nPosition = i;
    const sal_Int32 nNext = (nPosition + (bForward ? 1 : nCount - 1)) % nCount;
    mxMDI->set_current_document(mxMDI->get_document_id(nNext));
    return true;
}

bool EditorPanel::ShowTab(const OUString& rUrl)
{
    const int nDocId = TabOf(rUrl);
    if (nDocId == -1 || !mxMDI)
        return false;
    mxMDI->set_current_document(nDocId);
    return true;
}

void EditorPanel::SetCurrentTab(const OUString& rUrl)
{
    ShowTab(rUrl);
}

OUString EditorPanel::CurrentUrl() const
{
    if (!mxMDI)
        return {};
    const auto it = maContents.find(mxMDI->get_current_document());
    return it == maContents.end() ? OUString() : it->second.msUrl;
}

OUString EditorPanel::CurrentTitleLabel() const
{
    const DocumentContent* pContent = Showing();
    if (!pContent)
        return {};
    OUString aLabel = pContent->msLabel;
    if (aLabel.isEmpty())
        aLabel = DisplayName(pContent->msUrl);
    return (IsDirty(*pContent) ? u"*"_ustr : OUString()) + aLabel;
}

OUString EditorPanel::CurrentEncoding() const
{
    const OUString aUrl = CurrentUrl();
    if (aUrl.isEmpty())
        return {};
    const auto xDocument = DocumentOf(aUrl);
    if (!xDocument.is())
        return {};
    try
    {
        return xDocument->getEncoding();
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "cannot ask the encoding of " << aUrl << ": " << rException.Message);
        return {};
    }
}

sal_Int32 EditorPanel::TabCount() const { return mxMDI ? mxMDI->get_document_count() : 0; }

std::vector<TabState> EditorPanel::TabStates() const
{
    std::vector<TabState> aTabs;
    if (!mxMDI)
        return aTabs;
    // in the order of the strip, not the order the tabs were opened
    for (sal_Int32 i = 0; i < mxMDI->get_document_count(); ++i)
    {
        const int nDocId = mxMDI->get_document_id(i);
        const auto it = maContents.find(nDocId);
        if (it == maContents.end() || !it->second.mxView)
            continue;
        const code::CodeEditView::ViewState aState = it->second.mxView->GetViewState();
        TabState aTab;
        aTab.aUrl = it->second.msUrl;
        aTab.aLabel = it->second.msLabel;
        aTab.bUntitled = it->second.bUntitled;
        aTab.nLine = aState.aCaret.Line;
        aTab.nColumn = aState.aCaret.Column;
        aTab.nTop = aState.nTopLine;
        aTab.nLeft = aState.nLeftColumn;
        aTab.nZoom = it->second.mxView->GetZoom();
        // What the tab *is*, next to where the user stands in it: the encoding the
        // file was read as and the language chosen for it.  A reopened document
        // would otherwise decide both again -- from its bytes and its name -- and
        // come back a different document from the one that was left.
        if (const auto xDocument = DocumentOf(aTab.aUrl))
        {
            try
            {
                aTab.aEncoding = xDocument->getEncoding();
                aTab.aMimeType = xDocument->getForcedMimeType();
            }
            catch (const uno::Exception& rException)
            {
                SAL_WARN("scribe",
                         "the session cannot ask " << aTab.aUrl << ": " << rException.Message);
            }
        }
        aTabs.push_back(std::move(aTab));
    }
    return aTabs;
}

std::vector<TabEntry> EditorPanel::MenuTabs() const
{
    std::vector<TabEntry> aTabs;
    if (!mxMDI)
        return aTabs;
    // in the order of the strip, which is the order the menu lists them in; and
    // with the strip's own mark, asked the same way UpdateTabMark asks it, so the
    // star in the menu and the mark on the tab cannot disagree
    for (sal_Int32 i = 0; i < mxMDI->get_document_count(); ++i)
    {
        const auto it = maContents.find(mxMDI->get_document_id(i));
        if (it == maContents.end())
            continue;
        aTabs.push_back({ it->second.msUrl, it->second.msLabel, IsDirty(it->second) });
    }
    return aTabs;
}

void EditorPanel::ApplyIdentity(const OUString& rUrl, const OUString& rEncoding,
                                const OUString& rMimeType)
{
    if (rUrl.isEmpty())
        return;
    const auto xDocument = DocumentOf(rUrl);
    if (!xDocument.is())
        return;
    try
    {
        if (!rEncoding.isEmpty() && xDocument->getEncoding() != rEncoding)
        {
            // Two different documents answer to these words.  One still holds what
            // its file says, so what is wrong is how those bytes were read, and the
            // answer is to read them again -- which leaves the tab clean, as it was.
            // The other already holds what the user typed (a snapshot put back over
            // the file), and reading again would throw that away; for it, only the
            // bytes a later save will write change, which leaves the tab with
            // something to save -- as it does have: the file does not hold this
            // encoding yet.
            if (xDocument->getState() == css::code::document::DocumentState_MODIFIED)
                xDocument->setEncoding(rEncoding);
            else
                xDocument->reloadAsEncoding(rEncoding);
        }
        // Nothing on disk follows from the language: it says how to read the text
        // that is already there, and the event it sends is only the way to tell the
        // highlighting to start over.  The document's own state is untouched, so a
        // restored tab that was saved stays saved.
        if (xDocument->getForcedMimeType() != rMimeType)
            xDocument->setForcedMimeType(rMimeType);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe",
                 "cannot give " << rUrl << " back its encoding and language: "
                                << rException.Message);
    }
}

bool EditorPanel::RestoreTab(const TabState& rTab)
{
    if (!OpenTabFor(rTab.aUrl, rTab.aLabel, -1, rTab.bUntitled, false))
        return false;
    // Before the caret: re-reading the file as the encoding it really is moves the
    // text the caret was standing in.
    ApplyIdentity(rTab.aUrl, rTab.aEncoding, rTab.aMimeType);
    DocumentContent* pContent = ContentOf(TabOf(rTab.aUrl));
    if (!pContent || !pContent->mxView)
        return false;
    code::CodeEditView::ViewState aState;
    aState.aCaret.Line = rTab.nLine;
    aState.aCaret.Column = rTab.nColumn;
    aState.nTopLine = rTab.nTop;
    aState.nLeftColumn = rTab.nLeft;
    pContent->mxView->SetViewState(aState);
    pContent->mxView->SetZoom(rTab.nZoom);
    return true;
}

OUString EditorPanel::LanguageText() const
{
    const DocumentContent* pContent = Showing();
    if (!pContent || !pContent->mxView)
        return {};

    // The language the document is being read as: the one chosen under Syntax when
    // there is one, the one its name gave otherwise.  It is the document's own
    // answer, so a menu, the highlighting and this field cannot disagree.
    OUString aText = u"Plain Text"_ustr;
    const auto xDocument = DocumentOf(pContent->msUrl);
    try
    {
        aText = LanguageNameOf(pContent->msUrl,
                               xDocument.is() ? xDocument->getMimeType() : OUString());
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "the status bar cannot ask the document: " << rException.Message);
    }

    // After the language rather than in a field of its own: a tab that will not
    // take typing is still text read as some language -- and the original gives a
    // file that cannot be written no field of its own along the bottom either.
    if (pContent->mxView->IsObserveMode())
        aText += u"  Observing"_ustr;
    return aText;
}

OUString EditorPanel::SizeText() const
{
    const DocumentContent* pContent = Showing();
    if (!pContent || !pContent->mxView)
        return {};
    // The whole text rather than the selection, which is the caret's field's
    // business; the two numbers four spaces apart, as the original writes them.
    return u"length: "_ustr + OUString::number(pContent->mxView->TextLength())
           + u"    lines: "_ustr + OUString::number(pContent->mxView->LineCount());
}

OUString EditorPanel::PositionText() const
{
    const DocumentContent* pContent = Showing();
    if (!pContent || !pContent->mxView)
        return {};

    const code::CodeEditView& rView = *pContent->mxView;
    const code::CodeEditView::Status aStatus = rView.GetStatus();
    // The column a tab reaches to, not the character count: that is what the
    // original's Col is (SCI_GETCOLUMN), and it is the number that lines up with
    // what the eye sees under the caret.
    OUString aText = u"Ln: "_ustr + OUString::number(aStatus.nLine) + u"    Col: "_ustr
                     + OUString::number(aStatus.nColumn);

    // Where the caret stands in the whole file while it is the only thing there;
    // while something is selected, how big that is is the number being looked for.
    const sal_Int32 nChars = rView.SelectedChars();
    if (nChars > 0)
        aText += u"    Sel: "_ustr + OUString::number(nChars) + u" | "_ustr
                 + OUString::number(rView.SelectedLines());
    else
        aText += u"    Pos: "_ustr + OUString::number(rView.CaretOffset() + 1);
    return aText;
}

OUString EditorPanel::LineEndingText() const
{
    const DocumentContent* pContent = Showing();
    if (!pContent || !pContent->mxView)
        return {};

    // Named the way the original names them, since this field is where a user
    // reads which of the three a file turned out to be written with.
    using LineEnding = code::CodeEditView::LineEnding;
    switch (pContent->mxView->GetStatus().eLineEnding)
    {
        case LineEnding::CRLF:
            return u"Windows (CR LF)"_ustr;
        case LineEnding::CR:
            return u"Macintosh (CR)"_ustr;
        case LineEnding::Mixed:
            // the one case the original has no word for: it settles on one ending
            // for a file, never one per line
            return u"mixed endings"_ustr;
        case LineEnding::LF:
            return u"Unix (LF)"_ustr;
    }
    return {};
}

void EditorPanel::FocusEditor()
{
    DocumentContent* pContent = CurrentContent();
    if (pContent && pContent->mxView)
        pContent->mxView->TakeFocus();
}

FindOutcome EditorPanel::FindNext(const OUString& rFind, const FindOptions& rOptions,
                                               bool bBackward)
{
    FindOutcome aOutcome;
    DocumentContent* pContent = CurrentContent();
    if (!pContent || !pContent->mxView)
        return aOutcome;
    const code::CodeEditView::FindResult aResult
        = pContent->mxView->FindNext(rFind, ToEditorFindOptions(rOptions), bBackward);
    aOutcome.eStatus = ToFindStatus(aResult.eStatus);
    if (aResult.eStatus == code::CodeEditView::SearchStatus::Found)
        pContent->mxView->RevealRange(aResult.aRange, false);
    if (aResult.eStatus == code::CodeEditView::SearchStatus::Found && m_aChangedHdl)
        m_aChangedHdl();
    return aOutcome;
}

FindOutcome EditorPanel::ReplaceSelection(const OUString& rFind,
                                                       const OUString& rReplacement,
                                                       const FindOptions& rOptions)
{
    FindOutcome aOutcome;
    DocumentContent* pContent = CurrentContent();
    if (!pContent || !pContent->mxView)
        return aOutcome;
    const code::CodeEditView::ReplaceResult aResult = pContent->mxView->ReplaceSelection(
        rFind, rReplacement, ToEditorFindOptions(rOptions));
    aOutcome.eStatus = ToFindStatus(aResult.eStatus);
    aOutcome.nReplaced = aResult.nReplaced;
    if (aResult.nReplaced > 0 && m_aChangedHdl)
        m_aChangedHdl();
    return aOutcome;
}

FindOutcome EditorPanel::ReplaceAll(const OUString& rFind,
                                                 const OUString& rReplacement,
                                                 const FindOptions& rOptions)
{
    FindOutcome aOutcome;
    DocumentContent* pContent = CurrentContent();
    if (!pContent || !pContent->mxView)
        return aOutcome;
    const code::CodeEditView::ReplaceResult aResult
        = pContent->mxView->ReplaceAll(rFind, rReplacement, ToEditorFindOptions(rOptions));
    aOutcome.eStatus = ToFindStatus(aResult.eStatus);
    aOutcome.nReplaced = aResult.nReplaced;
    if (aResult.nReplaced > 0 && m_aChangedHdl)
        m_aChangedHdl();
    return aOutcome;
}

OUString EditorPanel::SelectedText() const
{
    const DocumentContent* pContent = Showing();
    if (!pContent || !pContent->mxView)
        return OUString();
    return pContent->mxView->GetSelectedText();
}

bool EditorPanel::DoEditCommand(EditCommand eCommand)
{
    DocumentContent* pContent = CurrentContent();
    if (!pContent || !pContent->mxView)
        return false;
    code::CodeEditView& rView = *pContent->mxView;
    switch (eCommand)
    {
        case EditCommand::Undo:
            rView.Undo();
            break;
        case EditCommand::Redo:
            rView.Redo();
            break;
        case EditCommand::Cut:
            rView.Cut();
            break;
        case EditCommand::Copy:
            rView.Copy();
            break;
        case EditCommand::Paste:
            rView.Paste();
            break;
        case EditCommand::SelectAll:
            rView.SelectAll();
            break;
    }
    // The caret and the text may have moved, which is what the tab's mark, the
    // status bar and the session all care about.
    if (m_aChangedHdl)
        m_aChangedHdl();
    return true;
}

bool EditorPanel::DoToolCommand(ToolCommand eCommand)
{
    DocumentContent* pContent = CurrentContent();
    if (!pContent || !pContent->mxView)
        return false;
    code::CodeEditView& rView = *pContent->mxView;

    // Observe mode is refused by the editor itself -- its Replace is the one place
    // every change goes through.  Refusing here too is not a second rule: it is how
    // the command can say "nothing happened" instead of claiming to have worked.
    const bool bChangesText = eCommand == ToolCommand::DuplicateLine
                              || eCommand == ToolCommand::DeleteLine
                              || eCommand == ToolCommand::UpperCase
                              || eCommand == ToolCommand::LowerCase
                              || eCommand == ToolCommand::InvertCase
                              || eCommand == ToolCommand::ToggleComment
                              || eCommand == ToolCommand::MoveLineUp
                              || eCommand == ToolCommand::MoveLineDown
                              || eCommand == ToolCommand::IndentBlock
                              || eCommand == ToolCommand::OutdentBlock
                              || eCommand == ToolCommand::TabsToSpaces
                              || eCommand == ToolCommand::SpacesToTabs;
    if (bChangesText && rView.IsObserveMode())
    {
        Tell(u"This tab is being observed, not edited."_ustr);
        return false;
    }

    switch (eCommand)
    {
        case ToolCommand::GoToLine:
            rView.GoToLine();
            break;
        case ToolCommand::DuplicateLine:
            rView.DuplicateLines();
            break;
        case ToolCommand::DeleteLine:
            rView.DeleteLines();
            break;
        case ToolCommand::SelectWord:
            rView.SelectWordAtCaret();
            break;
        case ToolCommand::UpperCase:
            rView.ChangeCase(code::CodeEditView::CaseKind::Upper);
            break;
        case ToolCommand::LowerCase:
            rView.ChangeCase(code::CodeEditView::CaseKind::Lower);
            break;
        case ToolCommand::InvertCase:
            rView.ChangeCase(code::CodeEditView::CaseKind::Invert);
            break;
        case ToolCommand::ToggleComment:
            rView.ToggleComment();
            break;
        case ToolCommand::MoveLineUp:
            rView.MoveLines(true);
            break;
        case ToolCommand::MoveLineDown:
            rView.MoveLines(false);
            break;
        case ToolCommand::IndentBlock:
            rView.IndentLines(false);
            break;
        case ToolCommand::OutdentBlock:
            rView.IndentLines(true);
            break;
        case ToolCommand::TabsToSpaces:
            // The whole tab, the way the line endings are converted: these two ask
            // the editor for its own conversion rather than a line at a time, so the
            // menu cannot mean something narrower than the key does.
            rView.ConvertIndentation(true);
            break;
        case ToolCommand::SpacesToTabs:
            rView.ConvertIndentation(false);
            break;
        case ToolCommand::ZoomIn:
        case ToolCommand::ZoomOut:
        case ToolCommand::ZoomReset:
            // The same notch and the same clamp Ctrl+wheel uses (a notch is 10%, and
            // SetZoom keeps it between MinZoom and MaxZoom), so the menu cannot put
            // the text at a level the wheel would never have chosen.
            rView.SetZoom(eCommand == ToolCommand::ZoomReset
                              ? 100
                              : rView.GetZoom() + (eCommand == ToolCommand::ZoomIn ? 10 : -10));
            break;
        case ToolCommand::ToggleObserveMode:
            rView.SetObserveMode(!rView.IsObserveMode());
            Tell(rView.IsObserveMode() ? u"Observing this file: it cannot be changed from here."_ustr
                                       : u"Observing stopped."_ustr);
            break;
    }
    // The caret, the selection and the text may all have moved; Go To Line moves
    // the caret alone, which is still what the status bar and the session keep.
    if (m_aChangedHdl)
        m_aChangedHdl();
    return true;
}

bool EditorPanel::DoFoldCommand(FoldCommand eCommand)
{
    DocumentContent* pContent = CurrentContent();
    if (!pContent || !pContent->mxView)
        return false;
    code::CodeEditView& rView = *pContent->mxView;
    bool bChanged = false;
    switch (eCommand)
    {
        case FoldCommand::Fold:
            bChanged = rView.Fold();
            break;
        case FoldCommand::Unfold:
            bChanged = rView.Unfold();
            break;
        case FoldCommand::FoldAll:
            bChanged = rView.FoldAll();
            break;
        case FoldCommand::UnfoldAll:
            bChanged = rView.UnfoldAll();
            break;
    }
    if (bChanged && m_aChangedHdl)
        m_aChangedHdl();
    return bChanged;
}

bool EditorPanel::CanFoldAtCaret() const
{
    const DocumentContent* pContent = Showing();
    return pContent && pContent->mxView && pContent->mxView->CanFold();
}

bool EditorPanel::CanUnfoldAtCaret() const
{
    const DocumentContent* pContent = Showing();
    return pContent && pContent->mxView && pContent->mxView->CanUnfold();
}

bool EditorPanel::HasFoldableBlocks() const
{
    const DocumentContent* pContent = Showing();
    return pContent && pContent->mxView && pContent->mxView->HasFoldingRanges();
}

bool EditorPanel::HasFoldedBlocks() const
{
    const DocumentContent* pContent = Showing();
    return pContent && pContent->mxView && pContent->mxView->HasFoldedRanges();
}

bool EditorPanel::IsObserveMode() const
{
    // Showing() rather than CurrentContent(), which is not a const member: the
    // status bar and the menu ask this while nothing is being changed.
    const DocumentContent* pContent = Showing();
    return pContent && pContent->mxView && pContent->mxView->IsObserveMode();
}

bool EditorPanel::CopyFileLocation(bool bWholePath)
{
    // An untitled tab has a file -- Scribe's own scratch file -- but copying that
    // path would hand the user a filename they never chose and cannot use.
    const OUString aUrl = CurrentUrl();
    if (aUrl.isEmpty() || IsUntitledUrl(aUrl) || !aUrl.startsWith(u"file://"))
        return false;

    OUString aText;
    if (bWholePath)
    {
        if (osl::FileBase::getSystemPathFromFileURL(aUrl, aText) != osl::FileBase::E_None
            || aText.isEmpty())
        {
            Tell(u"Cannot read this tab's path."_ustr);
            return false;
        }
    }
    else
        aText = DisplayName(aUrl);

    weld::Widget* pParent = const_cast<EditorPanel*>(this)->DialogParent();
    if (!pParent)
        return false;
    try
    {
        vcl::unohelper::TextDataObject::CopyStringTo(aText, pParent->get_clipboard());
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "cannot copy the file's name: " << rException.Message);
        Tell(u"Cannot write to the clipboard."_ustr);
        return false;
    }
    Tell(bWholePath ? u"File path copied"_ustr : u"File name copied"_ustr);
    return true;
}

bool EditorPanel::OpenContainingFolder()
{
    const OUString aUrl = CurrentUrl();
    const sal_Int32 nSlash = aUrl.lastIndexOf('/');
    if (aUrl.isEmpty() || IsUntitledUrl(aUrl) || nSlash <= 0 || !aUrl.startsWith(u"file://"))
        return false;

    // The parent as a URL of its own, which is what the service wants: the unix
    // implementation only takes the "it is a URL" branch when the string parses as
    // an absolute URI reference (shell/source/unix/exec/shellexec.cxx:96), and
    // URIS_ONLY is what says so without guessing.
    const OUString aFolder = aUrl.copy(0, nSlash) + u"/";
    try
    {
        auto xShell = css::system::SystemShellExecute::create(
            comphelper::getProcessComponentContext());
        xShell->execute(aFolder, OUString(), css::system::SystemShellExecuteFlags::URIS_ONLY);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "cannot open " << aFolder << ": " << rException.Message);
        Tell(u"Nothing here knows how to open this folder."_ustr);
        return false;
    }
    return true;
}

void EditorPanel::SettingsChanged()
{
    for (auto& [nDocId, rContent] : maContents)
    {
        if (rContent.mxView)
            rContent.mxView->SettingsChanged();
        UpdateTabMark(nDocId, rContent); // the mark may have changed shape
    }
}

void EditorPanel::SyncWithDocuments()
{
    if (!mxMDI)
        return;
    std::vector<int> aGone;
    for (auto& [nDocId, rContent] : maContents)
    {
        const auto xDocument = DocumentOf(rContent.msUrl);
        if (!xDocument.is())
        {
            aGone.push_back(nDocId);
            continue;
        }
        UpdateTabMark(nDocId, rContent);
        // Read again, or changed by something else: show what the document holds
        // now.  The view asks the document for its lines; it never owns them.
        if (rContent.mxView)
            rContent.mxView->Refresh();
    }
    for (int nDocId : aGone)
    {
        maContents.erase(nDocId);
        mxMDI->close_document(nDocId);
    }

    // The tabs were just re-read from the documents, so whatever the status bar
    // says about them -- the language, the encoding, the caret -- is out of date
    // whether the change came from typing, from a command or from a menu the shell
    // does not even see (the Syntax and Encoding ones come through the document).
    if (m_aChangedHdl)
        m_aChangedHdl();
}

IMPL_LINK(EditorPanel, CloseRequestHdl, int, nDocId, void)
{
    CloseTabOf(nDocId, true);
}

IMPL_LINK_NOARG(EditorPanel, CurrentDocumentHdl, int, void)
{
    if (m_aChangedHdl)
        m_aChangedHdl();
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
