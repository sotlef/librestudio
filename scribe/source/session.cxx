/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "session.hxx"

#include "editpanel.hxx"
#include "store.hxx"

#include <com/sun/star/code/document/DocumentState.hpp>
#include <com/sun/star/code/document/XDocumentManager.hpp>
#include <com/sun/star/code/document/XTextDocument.hpp>
#include <com/sun/star/code/document/theDocumentManager.hpp>
#include <comphelper/processfactory.hxx>
#include <osl/file.hxx>
#include <sal/log.hxx>
#include <sfx2/viewfrm.hxx>
#include <vcl/svapp.hxx>
#include <vcl/weld/MessageDialog.hxx>

#include <set>
#include <utility>

// Not "using namespace css", for the reason editpanel.cxx spells out: this file
// names both ::code and com::sun::star::code.
namespace uno = css::uno;

namespace scribe
{
namespace
{
// How often this happens belongs in a preferences dialog; Scribe has none yet,
// and a second is what "I did not lose what I typed" is worth.
constexpr sal_uInt64 SNAPSHOT_INTERVAL_MS = 1000;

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

/// the last path segment, which is how a file of ours is recognised in a
/// directory of them: the directories are flat and hold nothing else
OUString LeafOf(const OUString& rUrl)
{
    return rUrl.copy(rUrl.lastIndexOf('/') + 1);
}

/// everything in rDirectory that the session does not name, gone
void RemoveStrayFiles(const OUString& rDirectory, const std::set<OUString>& rKeep)
{
    if (rDirectory.isEmpty())
        return;
    osl::Directory aDirectory(rDirectory);
    if (aDirectory.open() != osl::FileBase::E_None)
        return;
    osl::DirectoryItem aItem;
    while (aDirectory.getNextItem(aItem) == osl::FileBase::E_None)
    {
        osl::FileStatus aStatus(osl_FileStatus_Mask_FileURL | osl_FileStatus_Mask_Type);
        if (aItem.getFileStatus(aStatus) != osl::FileBase::E_None || !aStatus.isRegular())
            continue;
        if (rKeep.contains(LeafOf(aStatus.getFileURL())))
            continue;
        osl::File::remove(aStatus.getFileURL());
    }
    aDirectory.close();
}
}

SessionKeeper::SessionKeeper(EditorPanel& rPanel)
    : m_rPanel(rPanel)
    , m_aTimer("scribe::SessionKeeper")
{
    m_aTimer.SetInvokeHandler(LINK(this, SessionKeeper, TimerHdl));
    m_aTimer.SetTimeout(SNAPSHOT_INTERVAL_MS);
}

SessionKeeper::~SessionKeeper() { m_aTimer.Stop(); }

void SessionKeeper::Start()
{
    if (!m_aTimer.IsActive())
        m_aTimer.Start();
}

void SessionKeeper::Changed()
{
    m_bDirty = true;
    Start();
}

IMPL_LINK_NOARG(SessionKeeper, TimerHdl, Timer*, void)
{
    // The periodic backup itself: each pass of the timer rewrites the snapshot
    // of a tab whose text is not what its file is, and leaves the clean ones
    // alone.  It is done by looking at the documents rather than at a flag set
    // on modification, which is what makes it catch the changes that do not
    // come from the editor -- a save among them -- and cost nothing when there
    // are none.
    SyncSnapshots();
    if (m_bDirty || m_bSnapshotsChanged)
    {
        m_bDirty = false;
        m_bSnapshotsChanged = false;
        SaveSession(CurrentSession());
    }
    Start();
}

void SessionKeeper::WriteNow()
{
    m_bDirty = false;
    SyncSnapshots();
    m_bSnapshotsChanged = false;
    SaveSession(CurrentSession());
}

uno::Reference<css::code::document::XTextDocument>
SessionKeeper::DocumentOf(const OUString& rUrl) const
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

void SessionKeeper::SyncSnapshots()
{
    m_bSnapshotsChanged = false;
    std::map<OUString, Snapshot> aNext;

    for (const TabState& rTab : m_rPanel.TabStates())
    {
        const auto xOld = m_aSnapshots.find(rTab.aUrl);
        // The text could not be looked at, so nothing is decided about the file
        // that holds the previous copy of it.
        const auto carry = [&] {
            if (xOld != m_aSnapshots.end())
                aNext[rTab.aUrl] = xOld->second;
        };

        const auto xDocument = DocumentOf(rTab.aUrl);
        if (!xDocument.is())
        {
            carry();
            continue;
        }

        OUString aText;
        try
        {
            aText = xDocument->getText();
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("scribe", "cannot read " << rTab.aUrl << " to back it up: "
                                              << rException.Message);
            carry();
            continue;
        }

        if (rTab.bUntitled)
        {
            // An untitled buffer has no file of its own, yet its text still has
            // to live in one somewhere.  Here it lives in the document itself:
            // an untitled tab's file is its own, in scratch/, which is why
            // making a tab needs no name from the user and why leaving the
            // application can be silent about it.
            if (xOld == m_aSnapshots.end() || xOld->second.aWritten != aText)
            {
                if (!WriteTextFile(rTab.aUrl, aText))
                    SAL_WARN("scribe", "cannot keep a new document's text in " << rTab.aUrl);
                else
                    m_bSnapshotsChanged = true;
            }
            aNext[rTab.aUrl] = Snapshot{ rTab.aUrl, aText, 0 };
            continue;
        }

        bool bDirty = false;
        try
        {
            bDirty = xDocument->getState() == css::code::document::DocumentState_MODIFIED;
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("scribe", "cannot tell whether " << rTab.aUrl << " is saved: "
                                                      << rException.Message);
            carry();
            continue;
        }
        if (!bDirty)
            continue; // what is on the disk is what the user has

        // One snapshot per tab, rewritten in place.  It is named once -- when
        // the tab first stops being what its file is -- and keeps that name
        // until the tab is saved or closed.
        OUString aSnapshotUrl;
        if (xOld != m_aSnapshots.end() && !xOld->second.aUrl.isEmpty()
            && xOld->second.aUrl != rTab.aUrl)
            aSnapshotUrl = xOld->second.aUrl;
        else
            aSnapshotUrl = NewSnapshotUrl(rTab.aLabel);
        if (aSnapshotUrl.isEmpty())
        {
            SAL_WARN("scribe", "nowhere to keep the unsaved changes of " << rTab.aUrl);
            carry();
            continue;
        }

        Snapshot aNew;
        aNew.aUrl = aSnapshotUrl;
        aNew.aWritten = xOld != m_aSnapshots.end() ? xOld->second.aWritten : OUString();
        aNew.nDiskModified = ModifiedOf(rTab.aUrl);
        if (aNew.aWritten != aText)
        {
            if (!WriteTextFile(aSnapshotUrl, aText))
            {
                SAL_WARN("scribe", "cannot write " << aSnapshotUrl);
                carry();
                continue;
            }
            aNew.aWritten = aText;
            m_bSnapshotsChanged = true;
        }
        aNext[rTab.aUrl] = std::move(aNew);
    }

    // A save, or a close, deletes the snapshot that stood for that tab.  That
    // is what makes the next start have nothing to ask about.
    for (const auto& [rUrl, rSnapshot] : m_aSnapshots)
    {
        if (aNext.contains(rUrl))
            continue;
        // An untitled tab's snapshot is the scratch file itself, which goes away
        // with the tab (EditorPanel removes it there, where the reason to is
        // known: the user named the document, or threw the note away).
        if (IsUntitledUrl(rUrl))
            continue;
        RemoveFile(rSnapshot.aUrl);
        m_bSnapshotsChanged = true;
    }
    m_aSnapshots = std::move(aNext);
}

SessionState SessionKeeper::CurrentSession() const
{
    SessionState aSession;
    aSession.aTabs = m_rPanel.TabStates();
    aSession.aCurrentUrl = m_rPanel.CurrentUrl();
    for (TabState& rTab : aSession.aTabs)
    {
        const auto it = m_aSnapshots.find(rTab.aUrl);
        // An untitled tab's file is its own; naming it again as a snapshot would
        // only give the same file two names in one record.
        if (it == m_aSnapshots.end() || it->second.aUrl == rTab.aUrl)
            continue;
        rTab.aSnapshot = it->second.aUrl;
        rTab.nDiskModified = it->second.nDiskModified;
    }
    return aSession;
}

bool SessionKeeper::ApplySnapshot(const OUString& rUrl, const OUString& rSnapshotText)
{
    const auto xDocument = DocumentOf(rUrl);
    if (!xDocument.is())
        return false;
    try
    {
        // The document's own text setter, so that the editor is told and the tab
        // comes back marked as having unsaved changes -- the tab the user left,
        // not a copy of the file.
        xDocument->setText(rSnapshotText);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "cannot put back what was typed into " << rUrl
                                                                  << ": " << rException.Message);
        return false;
    }
    return true;
}

bool SessionKeeper::AskAboutConflict(const OUString& rUrl)
{
    const OUString aLabel = EditorPanel::DisplayName(rUrl);
    std::unique_ptr<weld::MessageDialog> xBox(Application::CreateMessageDialog(
        DialogParent(), VclMessageType::Question, VclButtonsType::NONE,
        u"A file you were working on changed while you were not looking at it."_ustr));
    xBox->set_secondary_text(aLabel + u"\n" + rUrl);
    xBox->add_button(u"Put Back What I Typed"_ustr, RET_YES);
    xBox->add_button(u"Open The File As It Is"_ustr, RET_NO);
    xBox->set_default_response(RET_YES);
    const sal_Int32 nAnswer = xBox->run();
    return nAnswer != RET_NO;
}

bool SessionKeeper::Restore()
{
    SessionState aSession;
    if (!LoadSession(aSession))
        return false; // nothing readable; what the last run left stays as it is

    Prune(aSession);
    if (aSession.aTabs.empty())
        return false;

    const auto xManager = Manager();
    for (TabState& rTab : aSession.aTabs)
    {
        if (rTab.aUrl.isEmpty() || !xManager.is())
            continue;

        if (rTab.bUntitled)
        {
            // The scratch file is the document: there is nothing to put back
            // over it, and no file of the user's to disagree with.
            if (!EnsureScratchFile(rTab.aUrl))
                continue;
            OUString aText;
            ReadTextFile(rTab.aUrl, aText);
            if (!m_rPanel.RestoreTab(rTab))
                continue;
            m_aSnapshots[rTab.aUrl] = Snapshot{ rTab.aUrl, aText, 0 };
            continue;
        }

        OUString aSnapshotText;
        bool bApply = !rTab.aSnapshot.isEmpty() && ReadTextFile(rTab.aSnapshot, aSnapshotText);
        if (bApply)
        {
            // The modification time tracked with the snapshot says whether the
            // file moved in the meantime, and the user decides which of the two
            // texts is theirs.
            const bool bMoved = rTab.nDiskModified != 0 && ModifiedOf(rTab.aUrl) != rTab.nDiskModified;
            OUString aFileText;
            // Read the way the tab read it: comparing a CP1251 file's bytes as UTF-8
            // with the text the user left says "different" about a file that nobody
            // touched, and the question that asks is then a lie.
            const bool bSameText
                = ReadTextFile(rTab.aUrl, aFileText, rTab.aEncoding) && aFileText == aSnapshotText;
            if (bMoved && !bSameText && !AskAboutConflict(rTab.aUrl))
            {
                RemoveFile(rTab.aSnapshot);
                rTab.aSnapshot.clear();
                rTab.nDiskModified = 0;
                bApply = false;
            }
        }

        // The text goes in before the tab is made: the editor then reads a
        // document that already holds what the user left, and the caret of the
        // restored tab lands where it belongs the first time.
        uno::Reference<css::code::document::XTextDocument> xDocument;
        try
        {
            xDocument = uno::Reference<css::code::document::XTextDocument>(
                xManager->openDocument(rTab.aUrl), uno::UNO_QUERY);
        }
        catch (const uno::Exception& rException)
        {
            SAL_WARN("scribe", "a tab of the last session cannot be opened: "
                                   << rTab.aUrl << ": " << rException.Message);
            continue;
        }
        if (!xDocument.is())
            continue;
        if (bApply && !ApplySnapshot(rTab.aUrl, aSnapshotText))
            continue;
        if (!m_rPanel.RestoreTab(rTab))
            continue;
        if (bApply)
            m_aSnapshots[rTab.aUrl] = Snapshot{ rTab.aSnapshot, aSnapshotText, rTab.nDiskModified };
    }

    if (m_rPanel.TabCount() == 0)
    {
        // Nothing came back, so there is no session left to keep.
        DropSession();
        return false;
    }

    m_rPanel.SetCurrentTab(aSession.aCurrentUrl);
    // session.json is told what really came back: the tabs that are there, with
    // the snapshots that outlived the questions about them.
    WriteNow();
    return true;
}

void SessionKeeper::Prune(const SessionState& rSession)
{
    std::set<OUString> aKeep;
    for (const TabState& rTab : rSession.aTabs)
    {
        aKeep.insert(LeafOf(rTab.aUrl));
        if (!rTab.aSnapshot.isEmpty())
            aKeep.insert(LeafOf(rTab.aSnapshot));
    }

    // Only scratch/.  A file in backup/ is the only copy of something the user
    // typed, so what no session names is left alone rather than deleted -- a
    // backup directory is never swept, whatever turns out to be in it.  A file
    // in scratch/ is the document of a tab that no longer exists -- its text
    // was saved somewhere the user chose or thrown away on purpose -- and
    // nothing else ever clears it.
    RemoveStrayFiles(ScratchDirectory(), aKeep);
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
