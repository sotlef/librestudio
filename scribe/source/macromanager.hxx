/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <com/sun/star/frame/XDispatchRecorder.hpp>
#include <com/sun/star/frame/XDispatchRecorderSupplier.hpp>
#include <com/sun/star/uno/Any.hxx>
#include <com/sun/star/uno/Reference.hxx>
#include <com/sun/star/uno/Sequence.hxx>
#include <com/sun/star/beans/PropertyValue.hpp>
#include <com/sun/star/util/URL.hpp>
#include <rtl/ustring.hxx>
#include <sal/types.h>

#include <vector>

class SfxViewFrame;

namespace scribe
{
/// One argument of a recorded command, exactly as the dispatcher was given it.
/// The value stays an Any rather than being flattened to a string here: a macro
/// has to ask for the same command with the same arguments, and the flattening
/// belongs to the file (macros.json), where it is written down with the type it
/// was flattened as.
struct MacroArg
{
    OUString aName;
    css::uno::Any aValue;
};

/// One command of a macro: the .uno: name the user asked for, and what came with
/// it.  Nothing else -- which is the whole design of Scribe's macros: what a
/// macro holds is the commands, so everything the editor can be asked to do
/// through its own menu is something a macro can do.
struct MacroStep
{
    OUString aCommand;
    std::vector<MacroArg> aArgs;
};

/// A recording the user kept, under a name of their own.
struct Macro
{
    OUString aName;
    std::vector<MacroStep> aSteps;
};

/// A Macro menu of the shape this kind of editor has always had, and the same
/// idea rather than a programming language: press record, do the work, press
/// stop, and Scribe asks for those same commands again in the same order.
///
/// What is recorded is captured by the office's own mechanism rather than by a
/// hook of ours: the frame's dispatcher looks for a recorder on a property of the
/// frame before it calls any slot (SfxDispatcher::Call_Impl,
/// sfx2/source/control/dispatch.cxx:235-243) and hands it the command and its
/// arguments -- which is how the office records macros in its own modules.
/// StartRecording puts our recorder behind that property, so every command the
/// user asks for by menu, button or key comes past it, and nothing in the
/// scripting stack (Basic, the QuickJS provider) is involved: a macro here is a
/// list of commands, not a program.
///
/// The state belongs to the application rather than to a window, for the same
/// reason RunManager's does (source/runmanager.hxx): a recording outlives the
/// dialog and the pane that happen to be open while it is made.
class MacroManager final
{
public:
    static MacroManager& Get();

    bool IsRecording() const { return mbRecording; }
    bool IsPlaying() const { return mbPlaying; }

    /// Starts catching the commands rFrame's dispatcher runs.  False when a
    /// recording is already running or the frame will not take a recorder, which
    /// the caller says out loud rather than leaving as a silently empty macro.
    bool StartRecording(SfxViewFrame& rFrame);
    /// Stops catching and keeps what was caught as the macro Play will run.
    /// Returns how many commands it caught, which is what the user is told.
    sal_Int32 StopRecording();

    /// The last recording that was made, whether or not it was saved under a
    /// name; empty before anything has been recorded.
    const std::vector<MacroStep>& Last() const { return maLast; }

    /// Asks for every step again, in order, in rFrame.  Returns how many went
    /// through and stops at the first that did not, with a sentence for the user
    /// in rError: a macro that quietly does half its work is worse than one that
    /// says it stopped.
    sal_Int32 Play(SfxViewFrame& rFrame, const std::vector<MacroStep>& rSteps, OUString& rError);

    /// The saved macros, in the order the user saved them; read from
    /// <profile>/scribe/macros.json the first time anything asks for them.
    const std::vector<Macro>& Macros();
    /// Writes rSteps down as rName, replacing what was saved under that name
    /// before -- naming a macro again is how a user fixes one.
    bool SaveMacro(const OUString& rName, const std::vector<MacroStep>& rSteps);
    bool RemoveMacro(const OUString& rName);

    /// What a recording holds at the moment, one command per line.  The office
    /// asks a recorder for its macro as text (XDispatchRecorder::getRecordedMacro);
    /// Scribe has no script to hand over, so this is the honest answer -- and it
    /// is what makes a macros.json readable by eye worth checking by eye.
    OUString RecordedAsText() const;

    /// Called by the recorder behind the frame's property -- not by our own
    /// commands.  Ignored unless a recording is running.
    void NoteDispatch(const css::util::URL& rURL,
                      const css::uno::Sequence<css::beans::PropertyValue>& rArgs);

private:
    MacroManager();
    ~MacroManager();

    void Load();
    void Save() const;

    std::vector<Macro> maMacros;
    /// what is coming in right now, and the last thing that came in full
    std::vector<MacroStep> maRecording;
    std::vector<MacroStep> maLast;

    css::uno::Reference<css::frame::XDispatchRecorderSupplier> mxSupplier;
    css::uno::Reference<css::frame::XDispatchRecorder> mxRecorder;

    bool mbRecording = false;
    bool mbPlaying = false;
    bool mbLoaded = false;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
