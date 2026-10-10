/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <com/sun/star/code/core/Position.hpp>
#include <com/sun/star/code/core/Range.hpp>
#include <com/sun/star/code/index/Symbol.hpp>
#include <com/sun/star/uno/Sequence.hxx>

#include <vector>

namespace code
{
/// The scopes (namespaces, classes, ...) and the functions of one file, with
/// the part of the text each covers.  The symbol index knows where a name is,
/// not how far its body goes, so the extent is found in the text: from the
/// name to the first '{' that opens the body, and to its closing '}'.  A
/// declaration without a body has no extent.
class SymbolOutline
{
public:
    struct Entry
    {
        css::code::index::Symbol aSymbol;
        /// what it covers; only if bHasExtent
        css::code::core::Range aExtent;
        bool bHasExtent = false;
    };

    /// rLines are the file's lines, rSymbols its symbols.
    SymbolOutline(const std::vector<OUString>& rLines,
                  const css::uno::Sequence<css::code::index::Symbol>& rSymbols);

    /// the scopes, in the order of the file
    const std::vector<Entry>& Scopes() const { return m_aScopes; }
    /// the functions, in the order of the file; a function and its definition
    /// elsewhere are one entry, the definition
    const std::vector<Entry>& Functions() const { return m_aFunctions; }

    /// the innermost scope / function that holds the position, or -1
    int ScopeAt(const css::code::core::Position& rPosition) const;
    int FunctionAt(const css::code::core::Position& rPosition) const;

    static bool Contains(const css::code::core::Range& rRange,
                         const css::code::core::Position& rPosition);

private:
    std::vector<Entry> m_aScopes;
    std::vector<Entry> m_aFunctions;
};
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
