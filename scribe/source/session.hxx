/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "store.hxx"

#include <com/sun/star/code/document/XTextDocument.hpp>
#include <vcl/timer.hxx>

#include <map>

namespace scribe
{
class EditorPanel;

/// Scribe does not ask "save the changes?" when it is closed, and the user does
/// not lose anything for that.  This class is why.
///
/// Session snapshot and periodic backup -- the pair of habits a tabbed text
/// editor has taught the people who use one, here in the shape this tree's
/// services make natural:
///
///  - the text of every tab with unsaved changes is written to a file of its own
///    under <profile>/scribe/backup, every second while it is being typed in;
///  - scribe/session.json holds the tabs, in order, with the caret and the
///    scroll of each, the file each snapshot stands for and that file's
///    modification time;
///  - a document that is an untitled "New 1" is itself a file, in scratch/, and
///    is simply saved as it is typed in;
///  - at the next start the tabs are opened again, the snapshots are put back
///    over the files they came from, and those tabs are marked as having
///    unsaved changes -- exactly as the user left them;
///  - a file whose modification time moved while the user was not looking is
///    asked about before its snapshot is applied, rather than one of the two
///    texts being picked for the user;
///  - nothing waits for the application to end well.  Closing it cleanly deletes
///    the snapshots of what was saved (a save or a close does that); a power cut
///    leaves everything else in place.
class SessionKeeper final
{
public:
    explicit SessionKeeper(EditorPanel& rPanel);
    ~SessionKeeper();

    /// the periodic write
    void Start();
    /// Something changed (a tab, a caret, a text): the files are written soon,
    /// not per keystroke.
    void Changed();
    /// Puts back what the last run left.  Returns false when there was nothing
    /// to put back, which is how the application knows to open a first tab.
    bool Restore();
    /// Writes the snapshots and session.json now: at the end of a run, and
    /// whenever the application is about to lose the editor.
    void WriteNow();

private:
    /// one tab's snapshot: its file, the text last written there, and the file
    /// it stands for as it was when that happened
    struct Snapshot
    {
        OUString aUrl;
        OUString aWritten;
        sal_uInt64 nDiskModified = 0;
    };

    /// the snapshots that are still wanted: written for what is dirty, removed
    /// for what is clean -- recomputed from the documents, never tracked
    /// alongside them
    void SyncSnapshots();
    /// the tabs as they are now, with the snapshot of each filled in from what
    /// is actually written: what session.json is made of
    SessionState CurrentSession() const;
    /// the document of that URL, from the manager
    css::uno::Reference<css::code::document::XTextDocument> DocumentOf(const OUString& rUrl) const;
    /// puts the snapshot's text over the document of that file, which leaves it
    /// marked as having unsaved changes -- so the tab comes back saying what it
    /// said when the application went away
    bool ApplySnapshot(const OUString& rUrl, const OUString& rSnapshotText);
    /// The file moved since its snapshot was written: does the user want their
    /// text back, or the file as it is now?  True: put the text back.
    bool AskAboutConflict(const OUString& rUrl);
    /// drops the scratch files no restored tab refers to: the documents of tabs
    /// that are gone.  backup/ is deliberately left alone -- a file there is the
    /// only copy of something the user typed
    void Prune(const SessionState& rSession);

    DECL_LINK(TimerHdl, Timer*, void);

    EditorPanel& m_rPanel;
    std::map<OUString, Snapshot> m_aSnapshots; // by the document's URL
    Timer m_aTimer;
    bool m_bDirty = false;
    /// a snapshot file was written or removed since session.json was: what a
    /// save changes without touching a caret or a tab
    bool m_bSnapshotsChanged = false;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
