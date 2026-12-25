/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <rtl/ustring.hxx>
#include <sal/types.h>

#include <vector>

namespace scribe
{
/// What lives in <UserInstallation>/scribe, and how it is written.  A tabbed
/// editor keeps three things and so does Scribe: the list of the open tabs
/// with where the user stands in each, a copy of the text of every tab that has
/// changes that are not saved, and the untitled documents themselves.  Nothing
/// here waits for the application to end well: the files are written as the
/// user works, which is the only reason a reboot does not cost their notes.
///
/// The layout, next to the window and editor settings that code::Settings owns:
///
///   scribe/session.json    the tabs, in order, each with the file that holds
///                          what the user typed and where they were in it
///   scribe/backup/         snapshots of the unsaved changes of real files,
///                          <name>@<seconds> (the naming we follow)
///   scribe/scratch/        the untitled documents: "New 1" is this file, which
///                          is why closing the application can be silent about
///                          it -- its text has a home, just not one the user
///                          chose
///   scribe/recent_files.json  the files File > Recent Files lists, newest first
struct TabState
{
    /// the document's URL; for an untitled tab, its file in scratch/
    OUString aUrl;
    /// what the tab says: the file's name, or "New 3"
    OUString aLabel;
    bool bUntitled = false;
    /// the file in backup/ that holds the text the user has not saved; empty
    /// when the tab has no unsaved changes and so needs none
    OUString aSnapshot;
    /// the real file's modification time when that snapshot was taken, so that
    /// the next start can tell whether the file moved under the user (0: none)
    sal_uInt64 nDiskModified = 0;
    // where the user stands in the tab: the caret, and the line and column at
    // the top left of the window (not pixels: those mean other things in
    // another toolkit or at another zoom)
    sal_Int32 nLine = 0;
    sal_Int32 nColumn = 0;
    sal_Int32 nTop = 0;
    sal_Int32 nLeft = 0;
    int nZoom = 100;
    /// The encoding the file was read as, and the language the user chose for the
    /// tab.  Both belong to the document rather than to the text, so a snapshot
    /// cannot carry them -- and a reopened document, which reads its bytes fresh
    /// and judges the language by the file's name, has to be told them again or it
    /// comes back reading the file a different way from the one the user left.
    OUString aEncoding;
    OUString aMimeType;
};

struct SessionState
{
    std::vector<TabState> aTabs; // in the order of the tab strip
    OUString aCurrentUrl;        // the tab that was showing
};

/// <UserInstallation>/scribe, empty if there is no profile to write into
OUString ScribeDirectory();
/// where the snapshots of unsaved changes go; created when first needed
OUString BackupDirectory();
/// where the untitled documents live; created when first needed
OUString ScratchDirectory();

/// "New 3" and its file in scratch/ (the name is percent-encoded in the URL:
/// it is allowed to hold spaces)
OUString UntitledName(sal_Int32 nNumber);
OUString UrlOfUntitled(sal_Int32 nNumber);
/// the number of an untitled URL, -1 for any other URL
sal_Int32 UntitledNumberOf(const OUString& rUrl);
bool IsUntitledUrl(const OUString& rUrl);

/// Makes sure the file of an untitled document exists -- the document manager
/// reads what it is given, so there has to be something to read.
bool EnsureScratchFile(const OUString& rUrl);

/// A name for a new snapshot of a tab called rDisplayName, in backup/.  Unique:
/// two files of the same name edited in the same second are two snapshots.
OUString NewSnapshotUrl(const OUString& rDisplayName);

/// UTF-8, no byte-order mark, whole file at once -- what XTextDocument itself
/// writes, so a snapshot and the file it stands for cannot differ by a mark.
/// The three-argument pair is for a user's file, which is in whatever encoding its
/// document says it is: a snapshot is never that, so comparing the two needs the
/// file read as what it is, and writing a file back after naming it needs the same.
bool WriteTextFile(const OUString& rUrl, const OUString& rText);
bool WriteTextFile(const OUString& rUrl, const OUString& rText, const OUString& rEncoding);
bool ReadTextFile(const OUString& rUrl, OUString& rText);
bool ReadTextFile(const OUString& rUrl, OUString& rText, const OUString& rEncoding);
void RemoveFile(const OUString& rUrl);
/// Gives a file a new name, its bytes left exactly as they are -- what File >
/// Rename asks and WriteTextFile+RemoveFile would not do, since that pair writes
/// the tab's text over the file and so quietly saves what the user has not asked
/// to save.  False when rTo already holds a file or the move fails; the name being
/// taken is not a reason to overwrite somebody else's file.
bool RenameFile(const OUString& rFrom, const OUString& rTo);

/// the file's modification time as one number, 0 when there is no such file
/// (same shape as the compile-commands provider's, code/source/services/
/// compilecommands.cxx:206)
sal_uInt64 ModifiedOf(const OUString& rUrl);

/// session.json: false when there is no readable one.  A broken file is no
/// session, not a reason not to start -- but it is kept, not overwritten, so
/// what was in it can still be looked at.
bool LoadSession(SessionState& rSession);
void SaveSession(const SessionState& rSession);
/// removes session.json: there is nothing left to put back
void DropSession();

/// How many commands Run remembers.  A history is worth having at all for one
/// reason: the command a user wants next is nearly always one they ran recently,
/// and retyping a compiler invocation is the work this saves.
constexpr sal_Int32 LaunchHistorySize = 25;

/// launch_history.json: the commands Run has run, most recent first.  False when
/// there is no readable file, which is also how a first run says so.
bool LoadLaunchHistory(std::vector<OUString>& rCommands);
void SaveLaunchHistory(const std::vector<OUString>& rCommands);

/// How many files File > Recent Files remembers: ten rows, the way the menu's
/// keys name them (~1..~9 and 1~0, the same count "Code" keeps for its projects).
constexpr sal_Int32 RecentFilesSize = 10;

/// recent_files.json: the files Scribe opened last, most recent first.  False
/// when there is no readable file, which is also how a first run says so.
bool LoadRecentFiles(std::vector<OUString>& rFiles);
void SaveRecentFiles(const std::vector<OUString>& rFiles);

/// Makes rUrl the newest entry, unless it is empty or an untitled tab's scratch
/// file.  The list is read and written through the file rather than kept in
/// memory because the shell (in the executable) and the menu controller (in
/// scribeui) are both callers of this one shared library.
void NoteRecentFile(const OUString& rUrl);
/// Drops rUrl: a file renamed, deleted or no longer openable has no place here.
void RemoveRecentFile(const OUString& rUrl);
/// File > Recent Files > Clear List.
void ClearRecentFiles();
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
