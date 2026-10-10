/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "projectpages.hxx"

#include <com/sun/star/code/tool/CommandCategory.hpp>
#include <com/sun/star/code/tool/CommandDescription.hpp>
#include <com/sun/star/code/tool/CommandProperty.hpp>
#include <com/sun/star/code/tool/CommandPropertyState.hpp>
#include <com/sun/star/code/tool/XToolDescriptions.hpp>
#include <com/sun/star/code/tool/theToolDescriptions.hpp>
#include <comphelper/sequence.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>

using namespace css;
using namespace css::code::build;
using namespace css::code::project;

namespace codeservices
{
void AddRow(Rows& rRows, const OUString& rName, const OUString& rValue, const OUString& rDescription)
{
    if (!rValue.isEmpty())
        rRows.emplace_back(rName, rValue, rDescription, false, uno::Sequence<OUString>(), -1, false);
}

void AddPage(Pages& rPages, const OUString& rPath, const Rows& rRows)
{
    if (!rRows.empty())
        rPages.emplace_back(rPath, comphelper::containerToSequence(rRows));
}

OUString Joined(const std::vector<OUString>& rParts, std::u16string_view aSeparator)
{
    OUStringBuffer aText;
    for (const OUString& rPart : rParts)
    {
        if (aText.getLength())
            aText.append(aSeparator);
        aText.append(rPart);
    }
    return aText.makeStringAndClear();
}

namespace
{
std::vector<OUString> ToVector(const uno::Sequence<OUString>& rSequence)
{
    return std::vector<OUString>(rSequence.begin(), rSequence.end());
}

// What the tool descriptions service says of a command, page by page: one
// page per category that has something set, Other for what the description
// does not know.  What does not apply in the mode or the version of the tool
// is said so, not hidden.  Returns false when the service has no description
// for the program, and the caller shows the plain list.
bool CommandPages(const uno::Reference<uno::XComponentContext>& xContext, const OUString& rProgram,
                  const OUString& rVersion, const OUString& rMode,
                  const uno::Sequence<OUString>& rArguments, const OUString& rRoot, Pages& rPages,
                  const uno::Sequence<OUString>* pDefaults = nullptr)
{
    namespace tool = css::code::tool;
    if (rProgram.isEmpty())
        return false;
    try
    {
        const uno::Reference<tool::XToolDescriptions> xTools = tool::theToolDescriptions::get(xContext);
        const OUString aToolId = xTools->findTool(rProgram);
        if (aToolId.isEmpty())
            return false;
        // with defaults (a file against its target) the answer says what departs from them
        const tool::CommandDescription aCommand
            = pDefaults ? xTools->describeOverrides(aToolId, rMode, rVersion, *pDefaults, rArguments)
                        : xTools->describeCommand(aToolId, rMode, rVersion, rArguments);
        for (const tool::CommandCategory& rCategory : aCommand.Categories)
        {
            Rows aRows;
            for (const tool::CommandProperty& rProperty : rCategory.Properties)
            {
                OUString aText = Joined(ToVector(rProperty.Values));
                switch (rProperty.State)
                {
                    case tool::CommandPropertyState_NOT_IN_MODE:
                        aText += " (no effect in mode " + rProperty.Detail + ")";
                        break;
                    case tool::CommandPropertyState_NOT_YET:
                        aText += " (needs version " + rProperty.Detail + ")";
                        break;
                    case tool::CommandPropertyState_REMOVED:
                        aText += " (removed in version " + rProperty.Detail + ")";
                        break;
                    case tool::CommandPropertyState_DEPRECATED:
                        aText += " (deprecated since " + rProperty.Detail + ")";
                        break;
                    default:
                        break;
                }
                if (rProperty.Overridden)
                {
                    const std::vector<OUString> aInherited = ToVector(rProperty.InheritedValues);
                    if (rProperty.Values.hasElements())
                        aText += aInherited.empty() ? OUString(u"   [set for this file only]"_ustr)
                                                    : "   [overrides the target: " + Joined(aInherited) + "]";
                    else
                        aText.clear(); // nothing set here, and no default: an empty cell, in bold
                }
                // Bold: set here.  For a file that is what departs from its
                // target; for a target, what its command gives.  Normal: the
                // tool's default, or what the parent gave.  No value: an empty cell.
                // which of the choices it has: the value, when it is a single one of them
                sal_Int32 nSelected = -1;
                if (rProperty.Values.getLength() == 1)
                    for (sal_Int32 i = 0; i < rProperty.Choices.getLength(); ++i)
                        if (rProperty.Choices[i] == rProperty.Values[0])
                            nSelected = i;
                aRows.emplace_back(rProperty.Name, aText, rProperty.Description,
                                   pDefaults ? bool(rProperty.Overridden) : !rProperty.IsDefault,
                                   rProperty.Choices, nSelected, false);
            }
            AddPage(rPages, rRoot + "/" + rCategory.Name, aRows);
        }
        Rows aOther;
        AddRow(aOther, u"Other Options"_ustr, Joined(ToVector(aCommand.OtherArguments), u" "));
        AddPage(rPages, rRoot + "/Other", aOther);
        return true;
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code.services", "cannot describe a command: " << rException.Message);
        return false;
    }
}

// the options of a compile command, sorted into the rows of a page
struct CompileOptions
{
    std::vector<OUString> aIncludes, aSystemIncludes, aDefines, aOthers;
    OUString aStandard;
};

CompileOptions ParseCompileArguments(const uno::Sequence<OUString>& rArguments)
{
    CompileOptions aOptions;
    for (sal_Int32 i = 0; i < rArguments.getLength(); ++i)
    {
        const OUString& rArgument = rArguments[i];
        // "-I dir" and "-Idir" both
        auto valueOf = [&](std::u16string_view aFlag, OUString& rValue)
        {
            if (!rArgument.startsWith(aFlag))
                return false;
            if (rArgument.getLength() > static_cast<sal_Int32>(aFlag.size()))
                rValue = rArgument.copy(aFlag.size());
            else if (i + 1 < rArguments.getLength())
                rValue = rArguments[++i];
            return true;
        };
        OUString aValue;
        if (rArgument.startsWith("-std="))
            aOptions.aStandard = rArgument.copy(5);
        else if (valueOf(u"-isystem", aValue))
            aOptions.aSystemIncludes.push_back(aValue);
        else if (valueOf(u"-I", aValue))
            aOptions.aIncludes.push_back(aValue);
        else if (valueOf(u"-D", aValue))
            aOptions.aDefines.push_back(aValue);
        else
            aOptions.aOthers.push_back(rArgument);
    }
    return aOptions;
}
}

void AddCompilePages(const uno::Reference<uno::XComponentContext>& xContext,
                     const uno::Sequence<CompileSettings>& rSettings, bool bFile, Pages& rPages)
{
    // by the categories of the compiler's description, where it has one
    bool bDescribed = false;
    for (const CompileSettings& rCompile : rSettings)
    {
        const OUString aRoot = bFile ? u"Compiler"_ustr : "Compiler (" + rCompile.Language + ")";
        if (CommandPages(xContext, rCompile.Compiler, rCompile.CompilerVersion, u"Compile"_ustr,
                         rCompile.Arguments, aRoot, rPages,
                         bFile ? &rCompile.DefaultArguments : nullptr))
        {
            bDescribed = true;
            if (bFile)
            {
                Rows aDirectory;
                AddRow(aDirectory, u"Working Directory"_ustr, rCompile.WorkingDirectory);
                AddPage(rPages, u"Compiler/General"_ustr, aDirectory);
            }
        }
    }
    if (bDescribed)
        return;

    // no description of the compiler: the plain list; with several languages
    // the rows say which
    const bool bSeveral = rSettings.getLength() > 1;
    Rows aIncludes, aPreprocessor, aCommand;
    for (const CompileSettings& rCompile : rSettings)
    {
        const OUString aSuffix = bSeveral ? " (" + rCompile.Language + ")" : OUString();
        const CompileOptions aOptions = ParseCompileArguments(rCompile.Arguments);
        AddRow(aIncludes, "Include Directories" + aSuffix, Joined(aOptions.aIncludes));
        AddRow(aIncludes, "System Include Directories" + aSuffix, Joined(aOptions.aSystemIncludes));
        AddRow(aPreprocessor, "Preprocessor Definitions" + aSuffix, Joined(aOptions.aDefines));
        AddRow(aCommand, "Language" + aSuffix, rCompile.Language);
        AddRow(aCommand, "Language Standard" + aSuffix, aOptions.aStandard);
        AddRow(aCommand, "Other Options" + aSuffix, Joined(aOptions.aOthers, u" "));
        AddRow(aCommand, "Working Directory" + aSuffix, rCompile.WorkingDirectory);
    }
    AddPage(rPages, u"C/C++/General"_ustr, aIncludes);
    AddPage(rPages, u"C/C++/Preprocessor"_ustr, aPreprocessor);
    AddPage(rPages, u"C/C++/Command Line"_ustr, aCommand);
}

void AddLinkPages(const uno::Reference<uno::XComponentContext>& xContext,
                  const LinkSettings& rSettings, Pages& rPages)
{
    if (CommandPages(xContext, rSettings.Linker, rSettings.LinkerVersion, u"Link"_ustr,
                     rSettings.Arguments, u"Linker"_ustr, rPages))
        return;
    Rows aInput, aCommand;
    AddRow(aInput, u"Libraries"_ustr, Joined(ToVector(rSettings.Libraries)));
    AddRow(aInput, u"Library Directories"_ustr, Joined(ToVector(rSettings.LibraryDirectories)));
    AddRow(aCommand, u"Linker Language"_ustr, rSettings.Language);
    AddRow(aCommand, u"Linker Flags"_ustr, Joined(ToVector(rSettings.Flags), u" "));
    AddPage(rPages, u"Linker/Input"_ustr, aInput);
    AddPage(rPages, u"Linker/Command Line"_ustr, aCommand);
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
