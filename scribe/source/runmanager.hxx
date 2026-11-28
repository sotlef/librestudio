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
#include <vcl/timer.hxx>

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace scribe
{
/// Run: the command line the user typed, run from the folder of the tab that is
/// showing, with its printing kept here rather than in a window.
///
/// Three things decide the shape here.
///
/// The printing arrives from helper threads -- codeservices::RunProcess hands each
/// line to its sink from one thread per stream (code/source/services/process.hxx) --
/// and nothing may touch weld from a thread that is not the main one.  So the lines
/// are queued and a timer on the main thread moves them into the text, which batches
/// a chatty command into one update instead of one per line.
///
/// The pane that shows the text is a docking window a user can close, and closing it
/// must not cost them what the command printed.  So the text lives here and a pane
/// asks it for the whole of the text whenever it appears; a Generation() that moved
/// tells the pane to stop appending and read again.
///
/// And one command runs at a time: two at once would have to share one pane and
/// one Stop button, and say nothing about which printed what.
///
/// A process for the life of the application, reached through Get().  It outlives the
/// view shell and the panes on purpose: a pane being built, destroyed and rebuilt is
/// ordinary, and nothing that can come and go should own what must not.
class RunManager final
{
public:
    static RunManager& Get();

    /// what Run Again repeats; empty until something has been run
    const OUString& LastCommandLine() const { return msLast; }
    /// what the Run dialog lists, most recent first
    const std::vector<OUString>& History() const { return maHistory; }

    bool IsRunning() const { return mbRunning; }
    /// the whole printout, as it stands -- including the "> command" line the run
    /// started with, so that a pane opened later still says what was run
    const OUString& Text() const { return msText; }
    /// moves when Text() stops being what it was appended to (a Clear, or output
    /// long enough that the front of it had to go)
    sal_uInt64 Generation() const { return mnGeneration; }
    /// the pane's own first line, which says what is running or what the last one
    /// came back with
    OUString Headline() const;

    /// Runs rCommandLine in rWorkingDirectory (a file URL; empty leaves the program
    /// where Scribe itself started).  False when a command is already running -- the
    /// caller says so, because the answer the user wants is "the one that is running".
    bool Start(const OUString& rCommandLine, const OUString& rWorkingDirectory);
    /// asks the running command to stop; its printout gets a line saying that it did
    void Stop();
    void Clear();

    /// The pane that shows this, if there is one.  rSink is called on the main thread
    /// whenever there is something new to show; giving it an empty function (which is
    /// how a pane going away unsubscribes) means nobody is looking.  The number it
    /// answers with is this registration's name: a pane that is being torn down hands
    /// that back, and finds it clears somebody else's registration, which is the one
    /// thing about a docking window that can come and go that must not happen.
    sal_uInt64 SetSink(std::function<void()> aSink);
    void ClearSink(sal_uInt64 nToken);

    /// Stops the timer and waits for the thread, which is what quitting needs: the
    /// program the user started should not outlive the pane showing its printout.
    /// Safe to call twice.
    void Shutdown();

    ~RunManager();

private:
    RunManager();

    /// the worker: it only ever touches the members under maMutex and the cancel flag
    void Worker(OUString aProgram, std::vector<OUString> aArguments, OUString aWorkingDirectory);
    /// main thread: moves the queued lines into the text and ends the run
    void Drain();
    void Append(const OUString& rText);
    void Notify();
    void NoteRun(const OUString& rCommandLine);

    DECL_LINK(TimerHdl, Timer*, void);

    // guarded by maMutex: written by the worker and its stream threads
    std::mutex maMutex;
    std::vector<OUString> maPending;
    bool mbFinished = false;
    sal_Int32 mnExitCode = 0;
    bool mbCancelled = false;
    bool mbStartFailed = false;
    OUString msFailure;

    std::atomic<bool> mbCancelRequested{ false };
    std::thread maThread;

    // main thread only
    //
    // AutoTimer, not Timer, and that is a measured difference rather than a stylistic
    // one: the scheduler calls Task::SetDeletionFlags() before every Invoke(), and
    // Timer::SetDeletionFlags() switches a non-auto timer off (vcl/source/app/timer.cxx)
    // -- so a plain Timer here fires once per Start().  A command that finished inside
    // the first 120 ms looked perfect, and one that ran longer never said that it had
    // ended: the pane kept its headline and the manager kept believing it was running.
    AutoTimer maTimer;
    bool mbRunning = false;
    OUString msText;
    OUString msHeadlineCommand;
    /// what the headline says after the command once it has stopped: what it came
    /// back with, or that it was stopped rather than that it ran
    OUString msHeadlineTail;
    sal_uInt64 mnGeneration = 0;
    std::function<void()> maSink;
    sal_uInt64 mnSinkToken = 0;
    OUString msLast;
    std::vector<OUString> maHistory;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
