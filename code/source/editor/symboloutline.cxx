/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "symboloutline.hxx"

#include <com/sun/star/code/index/SymbolKind.hpp>
#include <rtl/character.hxx>

#include <algorithm>
#include <map>

using namespace css::code;
using namespace css::code::index;

namespace code
{
namespace
{
bool IsScope(SymbolKind eKind)
{
    return eKind == SymbolKind_NAMESPACE || eKind == SymbolKind_CLASS
           || eKind == SymbolKind_STRUCT || eKind == SymbolKind_UNION
           || eKind == SymbolKind_ENUM;
}

bool IsFunction(SymbolKind eKind)
{
    return eKind == SymbolKind_FUNCTION || eKind == SymbolKind_METHOD
           || eKind == SymbolKind_CONSTRUCTOR;
}

bool Before(const core::Position& rA, const core::Position& rB)
{
    return rA.Line < rB.Line || (rA.Line == rB.Line && rA.Column < rB.Column);
}

/// Reads the text from a position on, character by character, and does not
/// see what is in comments, strings, character literals and preprocessor lines.
class Scanner
{
public:
    explicit Scanner(const std::vector<OUString>& rLines)
        : m_rLines(rLines)
    {
    }

    /// the end of the body of a symbol that begins after rFrom, or false if it
    /// has none (a declaration).  bFunction: the colon of a constructor's
    /// initialisers is allowed, and braces in them do not open the body.
    bool FindExtentEnd(core::Position aFrom, bool bFunction, core::Position& rEnd) const
    {
        int nParen = 0;
        bool bInitialisers = false;
        char16_t cPrevious = 0; // the last significant character
        core::Position aOpen;
        bool bOpened = false;
        int nBrace = 0;
        State aState;
        for (core::Position aAt = aFrom; aAt.Line < static_cast<sal_Int32>(m_rLines.size());)
        {
            const OUString& rLine = m_rLines[aAt.Line];
            if (aAt.Column >= rLine.getLength())
            {
                // the end of a line ends a // comment and a preprocessor line,
                // unless a backslash carries it on
                if (aState.eMode == Mode::LineComment
                    || (aState.eMode == Mode::Preprocessor && !rLine.endsWith("\\")))
                    aState.eMode = Mode::Code;
                aState.bLineStart = true;
                ++aAt.Line;
                aAt.Column = 0;
                continue;
            }
            const char16_t c = rLine[aAt.Column];
            const char16_t cNext = aAt.Column + 1 < rLine.getLength() ? rLine[aAt.Column + 1] : 0;
            switch (aState.eMode)
            {
                case Mode::LineComment:
                case Mode::Preprocessor:
                    ++aAt.Column;
                    continue;
                case Mode::BlockComment:
                    if (c == '*' && cNext == '/')
                    {
                        aState.eMode = Mode::Code;
                        ++aAt.Column;
                    }
                    ++aAt.Column;
                    continue;
                case Mode::String:
                case Mode::Char:
                    if (c == '\\')
                        ++aAt.Column;
                    else if ((aState.eMode == Mode::String && c == '"')
                             || (aState.eMode == Mode::Char && c == '\''))
                        aState.eMode = Mode::Code;
                    ++aAt.Column;
                    continue;
                case Mode::Code:
                    break;
            }
            if (c == ' ' || c == '\t')
            {
                ++aAt.Column;
                continue;
            }
            if (c == '#' && aState.bLineStart)
            {
                aState.eMode = Mode::Preprocessor;
                continue;
            }
            aState.bLineStart = false;
            if (c == '/' && cNext == '/')
            {
                aState.eMode = Mode::LineComment;
                continue;
            }
            if (c == '/' && cNext == '*')
            {
                aState.eMode = Mode::BlockComment;
                aAt.Column += 2;
                continue;
            }
            if (c == '"')
            {
                aState.eMode = Mode::String;
                ++aAt.Column;
                continue;
            }
            // 1'000 is a number, not a character literal
            if (c == '\'' && !(rtl::isAsciiHexDigit(cPrevious) && rtl::isAsciiHexDigit(cNext)))
            {
                aState.eMode = Mode::Char;
                ++aAt.Column;
                continue;
            }

            if (!bOpened)
            {
                if (c == '(' || c == '[')
                    ++nParen;
                else if ((c == ')' || c == ']') && nParen > 0)
                    --nParen;
                else if (nParen == 0)
                {
                    if (c == ';')
                        return false; // a declaration
                    if (c == '=' && bFunction && cPrevious != '=' && cPrevious != '!'
                        && cPrevious != '<' && cPrevious != '>' && cNext != '=')
                        return false; // = default, = delete, = 0
                    if (c == ':' && cNext != ':' && cPrevious != ':' && bFunction)
                        bInitialisers = true;
                    if (c == '{')
                    {
                        // in the initialisers a brace after a name opens the
                        // value of a member; the body's follows ')' or '}'
                        const bool bValue = bInitialisers && cPrevious != ')' && cPrevious != '}';
                        if (!bValue)
                        {
                            bOpened = true;
                            aOpen = aAt;
                            nBrace = 1;
                        }
                        else
                            ++nBrace;
                    }
                    else if (c == '}' && nBrace > 0)
                        --nBrace;
                }
            }
            else
            {
                if (c == '{')
                    ++nBrace;
                else if (c == '}')
                {
                    --nBrace;
                    if (nBrace == 0)
                    {
                        rEnd = { aAt.Line, aAt.Column + 1 };
                        return true;
                    }
                }
            }
            cPrevious = c;
            ++aAt.Column;
        }
        (void)aOpen;
        return false;
    }

private:
    enum class Mode
    {
        Code,
        LineComment,
        BlockComment,
        String,
        Char,
        Preprocessor
    };
    struct State
    {
        Mode eMode = Mode::Code;
        bool bLineStart = true;
    };

    const std::vector<OUString>& m_rLines;
};
}

bool SymbolOutline::Contains(const core::Range& rRange, const core::Position& rPosition)
{
    return !Before(rPosition, rRange.Start) && Before(rPosition, rRange.End);
}

SymbolOutline::SymbolOutline(const std::vector<OUString>& rLines,
                             const css::uno::Sequence<Symbol>& rSymbols)
{
    const Scanner aScanner(rLines);
    // one entry per entity: the definition where there is one
    std::map<OUString, size_t> aFunctionOf;
    for (const Symbol& rSymbol : rSymbols)
    {
        const bool bScope = IsScope(rSymbol.Kind);
        const bool bFunction = IsFunction(rSymbol.Kind);
        if (!bScope && !bFunction)
            continue;
        Entry aEntry;
        aEntry.aSymbol = rSymbol;
        core::Position aEnd;
        if (aScanner.FindExtentEnd(rSymbol.Range.End, bFunction, aEnd))
        {
            aEntry.bHasExtent = true;
            aEntry.aExtent.Start = rSymbol.Range.Start;
            aEntry.aExtent.End = aEnd;
        }
        if (bScope)
        {
            // a forward declaration is no scope
            if (aEntry.bHasExtent)
                m_aScopes.push_back(std::move(aEntry));
            continue;
        }
        const auto it = aFunctionOf.find(rSymbol.Id);
        if (it == aFunctionOf.end())
        {
            aFunctionOf[rSymbol.Id] = m_aFunctions.size();
            m_aFunctions.push_back(std::move(aEntry));
        }
        else if (aEntry.bHasExtent && !m_aFunctions[it->second].bHasExtent)
            m_aFunctions[it->second] = std::move(aEntry);
    }
    // A class whose methods are defined here but declared elsewhere (the usual
    // .cpp next to its header) has no declaration in this file, yet it is the
    // scope those methods are in: the index names it as their Container.  It
    // is a scope of the file too, as far as its methods reach.
    {
        std::map<OUString, Entry> aImplied;
        for (const Entry& rFunction : m_aFunctions)
        {
            const OUString& rContainer = rFunction.aSymbol.Container;
            if (rContainer.isEmpty())
                continue;
            const bool bKnown = std::any_of(m_aScopes.begin(), m_aScopes.end(),
                                            [&](const Entry& rScope)
                                            { return rScope.aSymbol.QualifiedName == rContainer; });
            if (bKnown)
                continue;
            auto [it, bNew] = aImplied.try_emplace(rContainer);
            Entry& rScope = it->second;
            if (bNew)
            {
                const sal_Int32 nSplit = rContainer.lastIndexOf(u"::");
                rScope.aSymbol.Id = "implied:" + rContainer;
                rScope.aSymbol.QualifiedName = rContainer;
                rScope.aSymbol.Name = nSplit < 0 ? rContainer : rContainer.copy(nSplit + 2);
                rScope.aSymbol.Container = nSplit < 0 ? OUString() : rContainer.copy(0, nSplit);
                rScope.aSymbol.Kind = SymbolKind_CLASS;
                rScope.aSymbol.Url = rFunction.aSymbol.Url;
                rScope.aSymbol.Range = rFunction.aSymbol.Range;
            }
            else if (Before(rFunction.aSymbol.Range.Start, rScope.aSymbol.Range.Start))
                rScope.aSymbol.Range = rFunction.aSymbol.Range;
            if (rFunction.bHasExtent)
            {
                if (!rScope.bHasExtent)
                {
                    rScope.aExtent = rFunction.aExtent;
                    rScope.bHasExtent = true;
                }
                else
                {
                    if (Before(rFunction.aExtent.Start, rScope.aExtent.Start))
                        rScope.aExtent.Start = rFunction.aExtent.Start;
                    if (Before(rScope.aExtent.End, rFunction.aExtent.End))
                        rScope.aExtent.End = rFunction.aExtent.End;
                }
            }
        }
        for (auto& rImplied : aImplied)
            m_aScopes.push_back(std::move(rImplied.second));
    }

    const auto aByPlace = [](const Entry& rA, const Entry& rB)
    { return Before(rA.aSymbol.Range.Start, rB.aSymbol.Range.Start); };
    std::stable_sort(m_aScopes.begin(), m_aScopes.end(), aByPlace);
    std::stable_sort(m_aFunctions.begin(), m_aFunctions.end(), aByPlace);
}

namespace
{
int Innermost(const std::vector<SymbolOutline::Entry>& rEntries, const core::Position& rPosition)
{
    int nBest = -1;
    for (size_t i = 0; i < rEntries.size(); ++i)
        if (rEntries[i].bHasExtent && SymbolOutline::Contains(rEntries[i].aExtent, rPosition))
            nBest = static_cast<int>(i); // later starts are inner
    return nBest;
}
}

int SymbolOutline::ScopeAt(const core::Position& rPosition) const
{
    return Innermost(m_aScopes, rPosition);
}

int SymbolOutline::FunctionAt(const core::Position& rPosition) const
{
    return Innermost(m_aFunctions, rPosition);
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
