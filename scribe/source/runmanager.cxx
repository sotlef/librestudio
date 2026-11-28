/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "runmanager.hxx"

// The same helper Code's run controller runs a program with
// (code/source/runcontroller.cxx): it looks the program up in PATH, reads both of
// its streams at once so that a program that fills one pipe cannot deadlock, and
// polls a cancel flag while it waits, terminating the program when it says so.
#include "process.hxx"

#include "store.hxx"

#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>

#include <algorithm>

namespace scribe
{
namespace
{
/// How often the queued lines are moved into the text.  Short enough that a build
/// looks like it is going; long enough that a command printing ten thousand lines is
/// one update per 120 ms rather than ten thousand.
constexpr sal_Int32 DrainTimeoutMs = 120;

/// Roughly how much printout to keep.  Past this the front of it goes, because what
/// a user scrolls a long printout for is the failure at the bottom of it.
constexpr sal_Int32 MaxTextChars = 400000;

/// The words of the command line the user typed.  Quotes group words, and a backslash
/// in front of a quote or another backslash makes it one of the text; nothing else is
/// special, because nothing here goes through a shell -- which is what the Run dialog
/// says out loud, since a user who types "make | less" would otherwise get a program
/// called "make" with two arguments and no explanation of why it went quiet.
void SplitCommandLine(const OUString& rLine, OUString& rProgram,
                      std::vector<OUString>& rArguments)
{
    std::vector<OUString> aWords;
    // A buffer rather than an OUString: a word here is built one character at a time,
    // and OUString has no operator+= that takes a single character (its int constructor
    // is deleted on purpose, which is what makes the plain version of this fail to
    // compile instead of quietly costing a reallocation per character).
    OUStringBuffer aWord;
    // whether a word has been started, which is what makes an empty pair of quotes
    // an empty argument rather than no argument at all
    bool bStarted = false;
    sal_Unicode cQuote = 0;
    for (sal_Int32 i = 0; i < rLine.getLength(); ++i)
    {
        const sal_Unicode c = rLine[i];
        if (c == u'\\' && i + 1 < rLine.getLength()
            && (rLine[i + 1] == u'"' || rLine[i + 1] == u'\'' || rLine[i + 1] == u'\\'))
        {
            aWord.append(rLine[++i]);
            bStarted = true;
            continue;
        }
        if (cQuote != 0)
        {
            if (c == cQuote)
                cQuote = 0;
            else
                aWord.append(c);
            continue;
        }
        if (c == u'"' || c == u'\'')
        {
            cQuote = c;
            bStarted = true;
            continue;
        }
        if (c == u' ' || c == u'\t')
        {
            if (bStarted)
            {
                aWords.push_back(aWord.makeStringAndClear());
                bStarted = false;
            }
            continue;
        }
        aWord.append(c);
        bStarted = true;
    }
    if (bStarted)
        aWords.push_back(aWord.makeStringAndClear());

    if (aWords.empty())
        return;
    rProgram = aWords.front();
    rArguments.assign(aWords.begin() + 1, aWords.end());
}
}

RunManager& RunManager::Get()
{
    // One for the application, deliberately never destroyed.  A docking window comes
    // and goes every time a user hides and shows the pane, and the last thing wanted
    // is for the printout to depend on which of them outlived the other -- or on what
    // order the exit-time destructors happen to run in.
    static RunManager* pInstance = new RunManager;
    return *pInstance;
}

RunManager::RunManager()
    : maTimer("scribe RunManager")
{
    maTimer.SetTimeout(DrainTimeoutMs);
    maTimer.SetInvokeHandler(LINK(this, RunManager, TimerHdl));
    // The Run box's history is remembered between sessions, and an unreadable
    // file is simply no history -- the same judgement session.json gets.
    LoadLaunchHistory(maHistory);
}

RunManager::~RunManager() { Shutdown(); }

OUString RunManager::Headline() const
{
    if (msHeadlineCommand.isEmpty())
        return u"Nothing has been run yet."_ustr;
    if (mbRunning)
        return u"Running: "_ustr + msHeadlineCommand;
    return u"Last: "_ustr + msHeadlineCommand + msHeadlineTail;
}

bool RunManager::Start(const OUString& rCommandLine, const OUString& rWorkingDirectory)
{
    if (mbRunning)
        return false;

    OUString aProgram;
    std::vector<OUString> aArguments;
    SplitCommandLine(rCommandLine.trim(), aProgram, aArguments);
    if (aProgram.isEmpty())
        return false;

    {
        std::scoped_lock aGuard(maMutex);
        maPending.clear();
        mbFinished = false;
        mbStartFailed = false;
        msFailure.clear();
        mnExitCode = 0;
        mbCancelled = false;
    }
    mbCancelRequested = false;

    msHeadlineCommand = rCommandLine;
    msHeadlineTail.clear();
    Append(u"> "_ustr + rCommandLine + u"\n"_ustr);

    mbRunning = true;
    NoteRun(rCommandLine);
    maThread = std::thread(&RunManager::Worker, this, aProgram, aArguments, rWorkingDirectory);
    maTimer.Start();
    Notify();
    return true;
}

void RunManager::Stop()
{
    // RunProcess polls this every 200 ms and terminates the program's whole tree when
    // it answers true; the line saying the command was stopped is written by Drain,
    // from the same answer, so the printout and the pane cannot disagree.
    mbCancelRequested = true;
}

void RunManager::Clear()
{
    {
        std::scoped_lock aGuard(maMutex);
        maPending.clear();
    }
    msText.clear();
    ++mnGeneration;
    Notify();
}

sal_uInt64 RunManager::SetSink(std::function<void()> aSink)
{
    maSink = std::move(aSink);
    return ++mnSinkToken;
}

void RunManager::ClearSink(sal_uInt64 nToken)
{
    // The name has to match: a pane that is going away is allowed to unsubscribe
    // itself, never the one that replaced it.
    if (nToken == mnSinkToken)
        maSink = nullptr;
}

void RunManager::Shutdown()
{
    mbCancelRequested = true;
    maTimer.Stop();
    if (maThread.joinable())
        maThread.join();
    mbRunning = false;
    maSink = nullptr;
}

void RunManager::Worker(OUString aProgram, std::vector<OUString> aArguments,
                        OUString aWorkingDirectory)
{
    OUString aStartError;
    const sal_Int32 nExit = codeservices::RunProcess(
        aProgram, aArguments, aWorkingDirectory,
        [this](bool /*bStderr*/, const OUString& rLine)
        {
            // Called once per stream from a helper thread.  What it costs here is one
            // lock per line, which is why nothing else is done on this side of it.
            std::scoped_lock aGuard(maMutex);
            maPending.push_back(rLine);
        },
        [this] { return mbCancelRequested.load(); }, aStartError);

    std::scoped_lock aGuard(maMutex);
    mnExitCode = nExit;
    mbCancelled = mbCancelRequested.load();
    mbStartFailed = !aStartError.isEmpty();
    msFailure = aStartError;
    mbFinished = true;
}

IMPL_LINK_NOARG(RunManager, TimerHdl, Timer*, void)
{
    Drain();
}

void RunManager::Drain()
{
    std::vector<OUString> aLines;
    bool bFinished = false;
    bool bCancelled = false;
    bool bStartFailed = false;
    sal_Int32 nExit = 0;
    OUString aFailure;
    {
        std::scoped_lock aGuard(maMutex);
        aLines.swap(maPending);
        bFinished = mbFinished;
        if (bFinished)
        {
            mbFinished = false;
            bCancelled = mbCancelled;
            bStartFailed = mbStartFailed;
            aFailure = msFailure;
            nExit = mnExitCode;
        }
    }

    for (const OUString& rLine : aLines)
        Append(rLine + u"\n"_ustr);

    if (!bFinished)
    {
        // still running: only what the printout gained has to be shown
        Notify();
        return;
    }

    mbRunning = false;
    maTimer.Stop();
    if (maThread.joinable())
        maThread.join();

    if (bStartFailed)
    {
        Append(aFailure + u"\n"_ustr);
        msHeadlineTail = u"  (cannot be started)"_ustr;
    }
    else if (bCancelled)
    {
        Append(u"stopped\n"_ustr);
        msHeadlineTail = u"  (stopped)"_ustr;
    }
    else
    {
        Append(u"exited with code "_ustr + OUString::number(nExit) + u"\n\n"_ustr);
        msHeadlineTail = nExit == 0 ? u"  (done)"_ustr
                                    : u"  (exit code "_ustr + OUString::number(nExit) + u")"_ustr;
    }
    Notify();
}

void RunManager::Append(const OUString& rText)
{
    msText += rText;
    if (msText.getLength() > MaxTextChars)
    {
        // from the last line break that is still inside the limit, so that the front
        // of the printout goes a whole line at a time and the user never reads half a
        // line pretending to be a whole one
        sal_Int32 nFrom = msText.getLength() - MaxTextChars;
        sal_Int32 nCut = msText.indexOf('\n', nFrom);
        if (nCut == -1)
            nCut = nFrom;
        else
            ++nCut;
        msText = u"... earlier output dropped ..."_ustr + u"\n"_ustr + msText.copy(nCut);
        // the pane cannot append to what it has any more
        ++mnGeneration;
    }
}

void RunManager::Notify()
{
    if (maSink)
        maSink();
}

void RunManager::NoteRun(const OUString& rCommandLine)
{
    msLast = rCommandLine;
    // most recent first, and one entry per command: the same three lines are what
    // makes a remembered list useful rather than a list of everything ever typed
    maHistory.erase(std::remove(maHistory.begin(), maHistory.end(), rCommandLine),
                    maHistory.end());
    maHistory.insert(maHistory.begin(), rCommandLine);
    if (maHistory.size() > static_cast<size_t>(LaunchHistorySize))
        maHistory.resize(static_cast<size_t>(LaunchHistorySize));
    SaveLaunchHistory(maHistory);
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
