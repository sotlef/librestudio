/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <com/sun/star/code/semantic/XSemanticTokenProvider.hpp>
#include <com/sun/star/uno/Reference.hxx>
#include <rtl/ustring.hxx>

#include <vector>

namespace scribe
{
/// What Scribe knows of a language: enough to colour a text, nothing more.  No
/// parser, no grammar, no idea what a name means -- the shape the colouring in
/// this kind of editor has always had, and the same kind of machine it uses:
/// comments, strings, numbers, keywords and a couple of shapes per format (a
/// tag, a key, a heading).  The IDE asks clang instead and gets the truth; a
/// text editor has to work with a .json file that is not valid JSON, and a state
/// machine does that without waiting for anything.
///
/// The result goes to the editor as com.sun.star.code.semantic tokens, the same
/// way clang's answers do: one provider for the whole table, registered with
/// theSemanticTokenController, asked on a worker thread for the MIME type of
/// each open document, and re-asked a moment after every edit.
///
/// The provider for the whole table.  Stateless: the controller may call it
/// from several threads at once, for different documents.
css::uno::Reference<css::code::semantic::XSemanticTokenProvider> createLexicalTokenProvider();

/// One language of the table, as a menu needs it: what it is called and what to
/// hand to XTextDocument::ForcedMimeType to say that a document is written in it.
struct LanguageInfo
{
    OUString aName;
    /// the first of the MIME types the language answers to; a language with two
    /// of them (C has a source and a header type) is chosen by one
    OUString aMimeType;
};

/// The languages to list under Syntax, by name.
std::vector<LanguageInfo> KnownLanguages();

/// What the status bar calls the language of a document ("XML", "JSON", "Plain
/// Text" for anything the table has nothing to say about).  rMimeType is the
/// document's own answer -- the language the user chose, or what its name gave --
/// and the name is what is left when there is no document to ask.
OUString LanguageNameOf(const OUString& rUrl, const OUString& rMimeType);

/// The strings a line comment starts with in the language, the one to write first
/// at the front -- a language can answer to several (INI to ";" and to "#"), and
/// comments already in the text have to be recognised as they are.  Empty for a
/// language the table has nothing to say about, which is what leaves the editor to
/// go by the file name.  The same two arguments and the same order of preference as
/// LanguageNameOf.
std::vector<OUString> LineCommentMarksOf(const OUString& rUrl, const OUString& rMimeType);

/// The MIME types the table colours, for whoever asks the controller which
/// documents this provider is the one for.
std::vector<OUString> KnownMimeTypes();
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
