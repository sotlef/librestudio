/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "languages.hxx"

#include <com/sun/star/code/core/Position.hpp>
#include <com/sun/star/code/document/XDocument.hpp>
#include <com/sun/star/code/document/theDocumentManager.hpp>
#include <com/sun/star/code/semantic/SemanticToken.hpp>
#include <com/sun/star/code/semantic/SemanticTokenKind.hpp>
#include <com/sun/star/code/semantic/SemanticTokens.hpp>
#include <comphelper/processfactory.hxx>
#include <comphelper/sequence.hxx>
#include <cppuhelper/implbase.hxx>
#include <rtl/character.hxx>

#include <algorithm>
#include <vector>

using namespace css;
using namespace css::code::semantic;

namespace scribe
{
namespace
{
using Position = code::core::Position;

/// How a key is told from a value, which is the one thing that makes a config or
/// a data file readable rather than a wall of one colour.
enum class KeyValue
{
    None,
    /// "key": value -- the string before a colon names something (JSON, YAML)
    StringColon,
    /// property: value -- a word before a colon (CSS)
    WordColon,
    /// key = value -- a word before an equals sign (INI, TOML, Java properties)
    WordEquals
};

struct Language
{
    OUString aName; ///< what the status bar and the Language menu will say
    /// the file names this machine reads as this language; the provider is asked
    /// with a URL and a text, so this is what it can match on
    std::vector<OUString> aExtensions;
    /// ... and the MIME types those extensions get in
    /// code/source/services/common.cxx's GetMimeType, which is how the token
    /// controller decides that this provider is the one to ask.  The two lists
    /// have to agree, or the language of a file is never recognised.
    std::vector<OUString> aMimes;
    std::vector<OUString> aLineComments;
    OUString aBlockOpen, aBlockClose;
    /// the characters that begin a string
    OUString aQuotes;
    /// a backslash hides the next character inside a string
    bool bEscapes = true;
    /// a doubled quote opens a string that runs over the end of the line (Python)
    bool bTripleQuotes = false;
    bool bKeywordsCaseInsensitive = false;
    /// a line that begins with # is a directive, not a comment (C, C++)
    bool bPreprocessor = false;
    KeyValue eKeyValue = KeyValue::None;
    /// [section] alone on a line (INI, TOML)
    bool bSections = false;
    /// not this machine at all: tags and attributes
    bool bXml = false;
    /// nor this one: headings, fences, links
    bool bMarkdown = false;
    std::vector<OUString> aKeywords;
    std::vector<OUString> aTypes;
};

// The keyword lists are shared by the families that read alike.  What a
// highlighter needs is not a language's grammar but the words that should not
// come out the colour of a name the user typed, so one list covers the
// brace-and-semicolon family and each dialect only adds what it is known for.
const std::vector<OUString>& CurlyKeywords()
{
    static const std::vector<OUString> aList{ u"abstract"_ustr, u"and"_ustr,    u"as"_ustr,
        u"async"_ustr,     u"await"_ustr,   u"break"_ustr,    u"case"_ustr,     u"catch"_ustr,
        u"class"_ustr,     u"const"_ustr,   u"continue"_ustr, u"default"_ustr,  u"defer"_ustr,
        u"delete"_ustr,    u"do"_ustr,      u"elif"_ustr,     u"else"_ustr,     u"enum"_ustr,
        u"extends"_ustr,   u"extern"_ustr,  u"final"_ustr,    u"finally"_ustr,  u"fn"_ustr,
        u"for"_ustr,       u"fun"_ustr,     u"func"_ustr,     u"function"_ustr, u"if"_ustr,
        u"impl"_ustr,      u"import"_ustr,  u"in"_ustr,       u"inline"_ustr,   u"interface"_ustr,
        u"let"_ustr,       u"loop"_ustr,    u"match"_ustr,    u"mut"_ustr,      u"namespace"_ustr,
        u"new"_ustr,       u"operator"_ustr, u"or"_ustr,      u"package"_ustr,  u"pub"_ustr,
        u"public"_ustr,    u"private"_ustr, u"protected"_ustr, u"readonly"_ustr, u"return"_ustr,
        u"sealed"_ustr,    u"static"_ustr,  u"struct"_ustr,   u"super"_ustr,    u"switch"_ustr,
        u"synchronized"_ustr, u"template"_ustr, u"this"_ustr, u"throw"_ustr,    u"throws"_ustr,
        u"trait"_ustr,     u"try"_ustr,     u"typealias"_ustr, u"unless"_ustr,  u"unsafe"_ustr,
        u"until"_ustr,     u"use"_ustr,     u"using"_ustr,    u"val"_ustr,      u"var"_ustr,
        u"virtual"_ustr,   u"where"_ustr,   u"while"_ustr,    u"with"_ustr,     u"yield"_ustr };
    return aList;
}

const std::vector<OUString>& CurlyTypes()
{
    static const std::vector<OUString> aList{ u"bool"_ustr,    u"byte"_ustr,   u"char"_ustr,
        u"double"_ustr,  u"dyn"_ustr,     u"f32"_ustr,     u"f64"_ustr,     u"float"_ustr,
        u"i8"_ustr,      u"i16"_ustr,     u"i32"_ustr,     u"i64"_ustr,     u"int"_ustr,
        u"isize"_ustr,   u"long"_ustr,    u"number"_ustr,  u"object"_ustr,  u"rune"_ustr,
        u"short"_ustr,   u"signed"_ustr,  u"size_t"_ustr,  u"str"_ustr,     u"string"_ustr,
        u"u8"_ustr,      u"u16"_ustr,     u"u32"_ustr,     u"u64"_ustr,     u"uint"_ustr,
        u"usize"_ustr,   u"void"_ustr,    u"wchar_t"_ustr };
    return aList;
}

/// A word that stands for a value of its own, in whichever of these languages
/// it happens to appear.  Looked up as written, because "None" and "none" are
/// different words in the languages that care.
const std::vector<OUString>& Constants()
{
    static const std::vector<OUString> aList{ u"NULL"_ustr, u"None"_ustr,  u"Nothing"_ustr,
        u"True"_ustr,  u"False"_ustr, u"undefined"_ustr, u"nil"_ustr,     u"nullptr"_ustr,
        u"true"_ustr,  u"false"_ustr, u"null"_ustr,      u"this"_ustr,    u"self"_ustr };
    return aList;
}

std::vector<OUString> Merge(std::initializer_list<const std::vector<OUString>*> rLists)
{
    std::vector<OUString> aAll;
    for (const auto* pList : rLists)
        aAll.insert(aAll.end(), pList->begin(), pList->end());
    return aAll;
}

bool IsWordChar(sal_Unicode c)
{
    // Anything that is not ASCII and not punctuation counts as a name's letter,
    // rather than risk a character class call on a lone surrogate in a file
    // that was not valid UTF-8 to begin with.
    return rtl::isAsciiAlphanumeric(c) || c == u'_' || c > 0x7F;
}

/// The tokens, in the order the machine found them: the controller wants them
/// sorted and not overlapping, and walking the text left to right and top to
/// bottom gives both for free.
struct TokenSink
{
    std::vector<SemanticToken> maTokens;

    void add(sal_Int32 nLine, sal_Int32 nColumn, sal_Int32 nLength, SemanticTokenKind eKind)
    {
        if (nLength <= 0)
            return;
        SemanticToken aToken;
        aToken.Start.Line = nLine;
        aToken.Start.Column = nColumn;
        aToken.Length = nLength;
        aToken.Kind = eKind;
        aToken.Modifiers = 0;
        maTokens.push_back(aToken);
    }
};

void SplitLines(const OUString& rText, std::vector<OUString>& rLines)
{
    rLines.clear();
    sal_Int32 nStart = 0;
    for (;;)
    {
        const sal_Int32 nEnd = rText.indexOf('\n', nStart);
        if (nEnd == -1)
        {
            rLines.push_back(rText.copy(nStart));
            break;
        }
        rLines.push_back(nEnd > nStart && rText[nEnd - 1] == '\r'
                             ? rText.copy(nStart, nEnd - nStart - 1)
                             : rText.copy(nStart, nEnd - nStart));
        nStart = nEnd + 1;
    }
}

sal_Int32 FirstNotSpace(const OUString& rLine)
{
    sal_Int32 i = 0;
    while (i < rLine.getLength() && (rLine[i] == u' ' || rLine[i] == u'\t'))
        ++i;
    return i;
}

/// the first thing after this word, spaces left out: the question a key is
/// answered by
sal_Unicode CharAfter(const OUString& rLine, sal_Int32 nAfter)
{
    const OUString aRest = rLine.copy(std::min(nAfter, rLine.getLength()));
    const sal_Int32 n = FirstNotSpace(aRest);
    return n < aRest.getLength() ? aRest[n] : sal_Unicode(0);
}

// ---- the machine every language but two is read by --------------------------

void TokenizeGeneric(const std::vector<OUString>& rLines, const Language& rLang, TokenSink& rSink)
{
    // What came over from the line before: an unfinished comment, or the
    // triple-quoted string of a language that lets one.
    bool bInBlock = false;
    sal_Unicode cQuote = 0;

    for (size_t n = 0; n < rLines.size(); ++n)
    {
        const OUString& aLine = rLines[n];
        const sal_Int32 nLength = aLine.getLength();
        sal_Int32 i = 0;

        if (bInBlock)
        {
            const sal_Int32 nClose = rLang.aBlockClose.isEmpty()
                                         ? -1
                                         : aLine.indexOf(rLang.aBlockClose);
            if (nClose == -1)
            {
                rSink.add(n, 0, nLength, SemanticTokenKind_COMMENT);
                continue; // the whole line, and the next one as well
            }
            rSink.add(n, 0, nClose + rLang.aBlockClose.getLength(), SemanticTokenKind_COMMENT);
            i = nClose + rLang.aBlockClose.getLength();
            bInBlock = false;
        }
        if (cQuote != 0)
        {
            const sal_Int32 nClose = aLine.indexOf(cQuote);
            if (nClose == -1)
            {
                rSink.add(n, 0, nLength, SemanticTokenKind_STRING);
                continue;
            }
            rSink.add(n, 0, nClose + 1, SemanticTokenKind_STRING);
            i = nClose + 1;
            cQuote = 0;
        }

        // A directive, before anything else on the line.
        const sal_Int32 nIndent = FirstNotSpace(aLine);
        if (rLang.bPreprocessor && nIndent < nLength && aLine[nIndent] == u'#')
        {
            rSink.add(n, 0, nLength, SemanticTokenKind_PREPROCESSOR);
            continue;
        }
        // [section] alone on its line
        if (rLang.bSections && nIndent < nLength && aLine[nIndent] == u'[')
        {
            const sal_Int32 nClose = aLine.indexOf(']', nIndent);
            if (nClose != -1 && FirstNotSpace(aLine.copy(nClose + 1)) >= aLine.getLength() - nClose - 1)
            {
                rSink.add(n, nIndent, nClose + 1 - nIndent, SemanticTokenKind_TYPE);
                continue;
            }
        }

        while (i < nLength)
        {
            const sal_Unicode c = aLine[i];

            bool bComment = false;
            for (const OUString& aStart : rLang.aLineComments)
                if (!aStart.isEmpty() && aLine.match(aStart, i))
                {
                    rSink.add(n, i, nLength - i, SemanticTokenKind_COMMENT);
                    i = nLength;
                    bComment = true;
                    break;
                }
            if (bComment)
                break;

            if (!rLang.aBlockOpen.isEmpty() && aLine.match(rLang.aBlockOpen, i))
            {
                const sal_Int32 nClose = aLine.indexOf(rLang.aBlockClose,
                                                       i + rLang.aBlockOpen.getLength());
                if (nClose == -1)
                {
                    rSink.add(n, i, nLength - i, SemanticTokenKind_COMMENT);
                    bInBlock = true;
                    break;
                }
                rSink.add(n, i, nClose + rLang.aBlockClose.getLength() - i,
                          SemanticTokenKind_COMMENT);
                i = nClose + rLang.aBlockClose.getLength();
                continue;
            }

            if (rLang.aQuotes.indexOf(c) != -1)
            {
                const bool bTriple = rLang.bTripleQuotes && i + 2 < nLength && aLine[i + 1] == c
                                     && aLine[i + 2] == c;
                sal_Int32 j = i + (bTriple ? 3 : 1);
                sal_Int32 nEnd = -1;
                while (j < nLength)
                {
                    if (rLang.bEscapes && aLine[j] == u'\\')
                    {
                        j += 2;
                        continue;
                    }
                    if (bTriple && aLine[j] == c && j + 2 < nLength && aLine[j + 1] == c
                        && aLine[j + 2] == c)
                    {
                        nEnd = j + 3;
                        break;
                    }
                    if (!bTriple && aLine[j] == c)
                    {
                        nEnd = j + 1;
                        break;
                    }
                    ++j;
                }
                if (nEnd == -1)
                {
                    rSink.add(n, i, nLength - i, SemanticTokenKind_STRING);
                    if (bTriple)
                        cQuote = c; // only a string that may run over a line does
                    break;
                }
                const SemanticTokenKind eKind
                    = rLang.eKeyValue == KeyValue::StringColon && CharAfter(aLine, nEnd) == u':'
                          ? SemanticTokenKind_PROPERTY
                          : SemanticTokenKind_STRING;
                rSink.add(n, i, nEnd - i, eKind);
                i = nEnd;
                continue;
            }

            if (rtl::isAsciiDigit(c) && (i == 0 || !IsWordChar(aLine[i - 1])))
            {
                sal_Int32 j = i;
                // the tail of a literal belongs to it: 0x1f, 1.5, 12px, 1e-3
                // (the exponent's sign stops the walk, which is fine: what is
                // left over is not a name)
                while (j < nLength && (rtl::isAsciiAlphanumeric(aLine[j]) || aLine[j] == u'.'))
                    ++j;
                rSink.add(n, i, j - i, SemanticTokenKind_NUMBER);
                i = j;
                continue;
            }

            if (IsWordChar(c))
            {
                sal_Int32 j = i;
                while (j < nLength && IsWordChar(aLine[j]))
                    ++j;
                const OUString aWord = aLine.copy(i, j - i);
                const OUString aLookup = rLang.bKeywordsCaseInsensitive ? aWord.toAsciiLowerCase()
                                                                       : aWord;
                SemanticTokenKind eKind = SemanticTokenKind_LABEL; // drawn as plain text
                if (std::find(rLang.aKeywords.begin(), rLang.aKeywords.end(), aLookup)
                    != rLang.aKeywords.end())
                    eKind = SemanticTokenKind_KEYWORD;
                else if (std::find(rLang.aTypes.begin(), rLang.aTypes.end(), aLookup)
                         != rLang.aTypes.end())
                    eKind = SemanticTokenKind_TYPE;
                else if (std::find(Constants().begin(), Constants().end(), aWord)
                         != Constants().end())
                    eKind = SemanticTokenKind_KEYWORD;
                else if (rLang.eKeyValue == KeyValue::WordColon && CharAfter(aLine, j) == u':')
                    eKind = SemanticTokenKind_PROPERTY;
                else if (rLang.eKeyValue == KeyValue::WordEquals && CharAfter(aLine, j) == u'=')
                    eKind = SemanticTokenKind_PROPERTY;
                else if (j < nLength && aLine[j] == u'(')
                    eKind = SemanticTokenKind_FUNCTION;
                // A word the machine has nothing to say about gets no token at
                // all, which is what the editor draws as text: emitting one per
                // name would only cost memory.
                if (eKind != SemanticTokenKind_LABEL)
                    rSink.add(n, i, j - i, eKind);
                i = j;
                continue;
            }

            ++i;
        }
    }
}

// ---- XML and HTML -----------------------------------------------------------

/// Tags, attributes, comments, CDATA and the declarations.  Not a validator: it
/// colours what it recognises and carries on after whatever it does not, because
/// a config file that is two characters short of valid is still worth reading.
void TokenizeXml(const std::vector<OUString>& rLines, TokenSink& rSink)
{
    // A tag, a comment and a CDATA section may all be broken over lines, so
    // where the last line ended is part of the machine's state.
    enum class Where
    {
        Text,
        Tag,
        Comment,
        Data,
        Directive
    };
    Where eWhere = Where::Text;
    sal_Int32 nTagWords = 0; // the first word inside a tag names the element

    for (size_t n = 0; n < rLines.size(); ++n)
    {
        const OUString& aLine = rLines[n];
        const sal_Int32 nLength = aLine.getLength();
        sal_Int32 i = 0;

        // Reads on to the character that ends what is open, which is also the
        // end of the comment (--> ) and of the CDATA section (]]> ).
        auto closeUntil = [&](sal_Unicode cEnd, SemanticTokenKind eKind)
        {
            const sal_Int32 nEnd = aLine.indexOf(cEnd, i);
            const sal_Int32 nTo = nEnd == -1 ? nLength : nEnd + 1;
            rSink.add(n, i, nTo - i, eKind);
            i = nTo;
            return nEnd != -1;
        };

        while (i < nLength)
        {
            switch (eWhere)
            {
                case Where::Comment:
                    if (aLine.match(u"-->", i))
                    {
                        rSink.add(n, i, 3, SemanticTokenKind_COMMENT);
                        i += 3;
                        eWhere = Where::Text;
                    }
                    else
                        closeUntil(u'>', SemanticTokenKind_COMMENT);
                    break;
                case Where::Data:
                    if (aLine.match(u"]]>", i))
                    {
                        rSink.add(n, i, 3, SemanticTokenKind_STRING);
                        i += 3;
                        eWhere = Where::Text;
                    }
                    else
                        closeUntil(u'>', SemanticTokenKind_STRING);
                    break;
                case Where::Directive:
                    if (closeUntil(u'>', SemanticTokenKind_PREPROCESSOR))
                        eWhere = Where::Text;
                    break;
                case Where::Text:
                    if (aLine.match(u"<!--", i))
                    {
                        rSink.add(n, i, 4, SemanticTokenKind_COMMENT);
                        i += 4;
                        eWhere = Where::Comment;
                    }
                    else if (aLine.match(u"<![CDATA[", i))
                    {
                        rSink.add(n, i, 9, SemanticTokenKind_STRING);
                        i += 9;
                        eWhere = Where::Data;
                    }
                    else if (aLine.match(u"<!", i) || aLine.match(u"<?", i))
                        eWhere = Where::Directive;
                    else if (aLine[i] == u'&') // an entity is a name written as punctuation
                    {
                        const sal_Int32 nSemi = aLine.indexOf(u';', i);
                        if (nSemi == -1 || nSemi - i > 10)
                            ++i;
                        else
                        {
                            rSink.add(n, i, nSemi + 1 - i, SemanticTokenKind_OPERATOR);
                            i = nSemi + 1;
                        }
                    }
                    else if (aLine[i] == u'<')
                    {
                        ++i;
                        eWhere = Where::Tag;
                        nTagWords = 0;
                    }
                    else
                        ++i;
                    break;
                case Where::Tag:
                {
                    if (aLine[i] == u'>')
                    {
                        ++i;
                        eWhere = Where::Text;
                    }
                    else if (aLine.match(u"<!--", i))
                        eWhere = Where::Comment;
                    else if (aLine[i] == u'/' || aLine[i] == u'?' || aLine[i] == u'!')
                        ++i; // the slash of a closing tag, the tail of a processing one
                    else if (aLine[i] == u'=')
                    {
                        rSink.add(n, i, 1, SemanticTokenKind_OPERATOR);
                        ++i;
                    }
                    else if (aLine[i] == u'"' || aLine[i] == u'\'')
                    {
                        const sal_Unicode cQuote = aLine[i];
                        const sal_Int32 nClose = aLine.indexOf(cQuote, i + 1);
                        const sal_Int32 nTo = nClose == -1 ? nLength : nClose + 1;
                        rSink.add(n, i, nTo - i, SemanticTokenKind_STRING);
                        i = nTo;
                    }
                    else if (IsWordChar(aLine[i]))
                    {
                        sal_Int32 j = i;
                        while (j < nLength
                               && (IsWordChar(aLine[j]) || aLine[j] == u':' || aLine[j] == u'-'
                                   || aLine[j] == u'.'))
                            ++j;
                        // The element's own name, or an attribute of it: what is
                        // followed by an equals sign is an attribute, the first
                        // word of the tag is the element, and the rest are
                        // attributes with no value ("checked", "async").
                        const bool bAttribute = nTagWords > 0 || CharAfter(aLine, j) == u'=';
                        ++nTagWords;
                        rSink.add(n, i, j - i, bAttribute ? SemanticTokenKind_PROPERTY
                                                          : SemanticTokenKind_TYPE);
                        i = j;
                    }
                    else
                        ++i;
                    break;
                }
            }
        }
    }
}

// ---- Markdown ---------------------------------------------------------------

/// Headings, fences, quotes, list bullets, inline code, links -- the shapes a
/// reader's eye uses to find its place in a text file.
void TokenizeMarkdown(const std::vector<OUString>& rLines, TokenSink& rSink)
{
    bool bFence = false;
    for (size_t n = 0; n < rLines.size(); ++n)
    {
        const OUString& aLine = rLines[n];
        const sal_Int32 nLength = aLine.getLength();
        const sal_Int32 nIndent = FirstNotSpace(aLine);
        if (nIndent >= nLength)
            continue;

        if (aLine.match(u"```", nIndent) || aLine.match(u"~~~", nIndent))
        {
            rSink.add(n, nIndent, nLength - nIndent, SemanticTokenKind_PREPROCESSOR);
            bFence = !bFence;
            continue;
        }
        if (bFence)
            continue; // the text inside a block is left plain, on purpose

        if (aLine[nIndent] == u'#')
        {
            rSink.add(n, 0, nLength, SemanticTokenKind_TYPE);
            continue;
        }
        if (aLine[nIndent] == u'>')
        {
            rSink.add(n, 0, nLength, SemanticTokenKind_COMMENT);
            continue;
        }

        for (sal_Int32 i = nIndent; i < nLength; ++i)
        {
            const sal_Unicode c = aLine[i];
            if ((c == u'-' || c == u'*' || c == u'+') && i == nIndent && i + 1 < nLength
                && (aLine[i + 1] == u' ' || aLine[i + 1] == u'\t'))
            {
                rSink.add(n, i, 1, SemanticTokenKind_OPERATOR); // a bullet
                continue;
            }
            if (c == u'`')
            {
                const sal_Int32 nClose = aLine.indexOf(u'`', i + 1);
                if (nClose == -1)
                    break;
                rSink.add(n, i, nClose + 1 - i, SemanticTokenKind_STRING);
                i = nClose;
                continue;
            }
            if (c == u'[')
            {
                const sal_Int32 nClose = aLine.indexOf(u']', i + 1);
                if (nClose == -1)
                    continue;
                rSink.add(n, i, nClose + 1 - i, SemanticTokenKind_PROPERTY);
                if (nClose + 1 < nLength && aLine[nClose + 1] == u'(')
                {
                    const sal_Int32 nBracket = aLine.indexOf(u')', nClose + 2);
                    const sal_Int32 nTo = nBracket == -1 ? nLength : nBracket + 1;
                    rSink.add(n, nClose + 1, nTo - nClose - 1, SemanticTokenKind_STRING);
                    if (nBracket != -1)
                        i = nBracket;
                }
                i = nClose > i ? nClose : i;
                continue;
            }
            if (c == u'*' || c == u'_' || c == u'#')
                rSink.add(n, i, 1, SemanticTokenKind_OPERATOR); // the marks of emphasis
        }
    }
}

void Tokenize(const OUString& rText, const Language& rLang, TokenSink& rSink)
{
    std::vector<OUString> aLines;
    SplitLines(rText, aLines);
    if (rLang.bXml)
        TokenizeXml(aLines, rSink);
    else if (rLang.bMarkdown)
        TokenizeMarkdown(aLines, rSink);
    else
        TokenizeGeneric(aLines, rLang, rSink);
}

const std::vector<Language>& Table()
{
    static const std::vector<Language> aTable = [] {
        std::vector<Language> aList;

        // C: the preprocessor on its own lines, /* */ and both quotes.
        Language aC;
        aC.aName = u"C"_ustr;
        aC.aExtensions = { u"c"_ustr, u"h"_ustr };
        aC.aMimes = { u"text/x-csrc"_ustr, u"text/x-chdr"_ustr };
        aC.aLineComments = { u"//"_ustr };
        aC.aBlockOpen = u"/*"_ustr;
        aC.aBlockClose = u"*/"_ustr;
        aC.aQuotes = u"\"'"_ustr;
        aC.bPreprocessor = true;
        aC.aKeywords = Merge({ &CurlyKeywords() });
        aC.aTypes = Merge({ &CurlyTypes() });
        for (const auto& rWord : { u"auto"_ustr, u"register"_ustr, u"restrict"_ustr,
                                   u"sizeof"_ustr, u"typedef"_ustr, u"union"_ustr, u"_Bool"_ustr })
            aC.aKeywords.push_back(rWord);
        aList.push_back(aC);

        Language aCpp(aC);
        aCpp.aName = u"C++"_ustr;
        aCpp.aExtensions = { u"cpp"_ustr, u"cxx"_ustr, u"cc"_ustr,  u"hpp"_ustr,
                             u"hxx"_ustr, u"hh"_ustr,  u"inl"_ustr, u"ipp"_ustr };
        aCpp.aMimes = { u"text/x-c++src"_ustr, u"text/x-c++hdr"_ustr };
        for (const auto& rWord : { u"co_await"_ustr, u"co_return"_ustr, u"concept"_ustr,
                                   u"noexcept"_ustr, u"override"_ustr, u"requires"_ustr,
                                   u"template"_ustr, u"throw"_ustr, u"using"_ustr, u"virtual"_ustr })
            aCpp.aKeywords.push_back(rWord);
        for (const auto& rWord : { u"auto"_ustr, u"char8_t"_ustr, u"char16_t"_ustr,
                                   u"char32_t"_ustr, u"string"_ustr })
            aCpp.aTypes.push_back(rWord);
        aList.push_back(aCpp);

        // The brace-and-semicolon languages this table has nothing particular
        // to say about: the generic machine and the shared lists are enough to
        // read them, which is the whole point of the machine being a table.
        Language aCurly(aC);
        aCurly.aName = u"Java"_ustr;
        aCurly.aExtensions = { u"java"_ustr, u"cs"_ustr, u"kt"_ustr, u"kts"_ustr, u"scala"_ustr,
                               u"swift"_ustr, u"groovy"_ustr };
        aCurly.aMimes = { u"text/x-java-source"_ustr, u"text/x-csharp"_ustr,
                          u"text/x-kotlin"_ustr,      u"text/x-scala"_ustr, u"text/x-swift"_ustr };
        aCurly.bPreprocessor = false;
        aList.push_back(aCurly);

        Language aScript;
        aScript.aName = u"JavaScript"_ustr;
        aScript.aExtensions = { u"js"_ustr, u"jsx"_ustr, u"mjs"_ustr, u"cjs"_ustr, u"ts"_ustr,
                                u"tsx"_ustr };
        aScript.aMimes = { u"text/javascript"_ustr, u"text/x-typescript"_ustr };
        aScript.aLineComments = { u"//"_ustr };
        aScript.aBlockOpen = u"/*"_ustr;
        aScript.aBlockClose = u"*/"_ustr;
        aScript.aQuotes = u"\"'`"_ustr;
        aScript.aKeywords = Merge({ &CurlyKeywords() });
        aScript.aTypes = Merge({ &CurlyTypes() });
        aList.push_back(aScript);

        // The scripting and system languages.  These were one entry until the
        // comment command began asking the table what mark to write.  One entry
        // cannot answer that: a list of marks is what the colourer recognises -- any
        // of them begins a comment -- while the command has to write the one the
        // language really uses, and here those differ.  So the entry is per language
        // now; the rest of its shape is what the single entry gave every one of
        // these extensions before.
        auto aScriptish = [](OUString aName, std::vector<OUString> aExtensions,
                             std::vector<OUString> aMimes, OUString aLineComment)
        {
            Language aLang;
            aLang.aName = aName;
            aLang.aExtensions = aExtensions;
            aLang.aMimes = aMimes;
            aLang.aLineComments = { aLineComment };
            aLang.aBlockOpen = u"/*"_ustr;
            aLang.aBlockClose = u"*/"_ustr;
            aLang.aQuotes = u"\"'`"_ustr;
            aLang.aKeywords = Merge({ &CurlyKeywords() });
            aLang.aTypes = Merge({ &CurlyTypes() });
            return aLang;
        };
        aList.push_back(aScriptish(u"Rust"_ustr, { u"rs"_ustr }, { u"text/rust"_ustr }, u"//"_ustr));
        aList.push_back(aScriptish(u"Go"_ustr, { u"go"_ustr }, { u"text/x-go"_ustr }, u"//"_ustr));
        aList.push_back(
            aScriptish(u"PHP"_ustr, { u"php"_ustr }, { u"text/x-php"_ustr }, u"//"_ustr));
        aList.push_back(aScriptish(u"Gradle"_ustr, { u"gradle"_ustr }, {}, u"//"_ustr));
        aList.push_back(
            aScriptish(u"Ruby"_ustr, { u"rb"_ustr }, { u"text/x-ruby"_ustr }, u"#"_ustr));
        aList.push_back(aScriptish(u"Perl"_ustr, { u"pl"_ustr, u"pm"_ustr },
                                   { u"text/x-perl"_ustr }, u"#"_ustr));
        aList.push_back(
            aScriptish(u"CMake"_ustr, { u"cmake"_ustr }, { u"text/x-cmake"_ustr }, u"#"_ustr));
        aList.push_back(aScriptish(u"Lua"_ustr, { u"lua"_ustr }, { u"text/x-lua"_ustr }, u"--"_ustr));

        Language aPython;
        aPython.aName = u"Python"_ustr;
        aPython.aExtensions = { u"py"_ustr, u"pyw"_ustr };
        aPython.aMimes = { u"text/x-python"_ustr };
        aPython.aLineComments = { u"#"_ustr };
        aPython.aQuotes = u"\"'"_ustr;
        aPython.bTripleQuotes = true;
        aPython.aKeywords = { u"and"_ustr,      u"as"_ustr,     u"assert"_ustr, u"async"_ustr,
                              u"await"_ustr,    u"break"_ustr,  u"class"_ustr,  u"continue"_ustr,
                              u"def"_ustr,      u"del"_ustr,    u"elif"_ustr,   u"else"_ustr,
                              u"except"_ustr,   u"finally"_ustr, u"for"_ustr,   u"from"_ustr,
                              u"global"_ustr,   u"if"_ustr,     u"import"_ustr, u"in"_ustr,
                              u"is"_ustr,       u"lambda"_ustr, u"nonlocal"_ustr, u"not"_ustr,
                              u"or"_ustr,       u"pass"_ustr,   u"raise"_ustr,  u"return"_ustr,
                              u"try"_ustr,      u"while"_ustr,  u"with"_ustr,   u"yield"_ustr,
                              u"self"_ustr };
        aPython.aTypes = { u"bool"_ustr, u"bytes"_ustr, u"complex"_ustr, u"dict"_ustr,
                           u"float"_ustr, u"int"_ustr,  u"list"_ustr,    u"object"_ustr,
                           u"set"_ustr,   u"str"_ustr,  u"tuple"_ustr,   u"type"_ustr };
        aList.push_back(aPython);

        Language aJson;
        aJson.aName = u"JSON"_ustr;
        aJson.aExtensions = { u"json"_ustr, u"jsonc"_ustr, u"json5"_ustr };
        aJson.aMimes = { u"application/json"_ustr };
        aJson.aQuotes = u"\""_ustr;
        aJson.eKeyValue = KeyValue::StringColon;
        aJson.aKeywords = { u"true"_ustr, u"false"_ustr, u"null"_ustr };
        aList.push_back(aJson);

        Language aXml;
        aXml.aName = u"XML"_ustr;
        aXml.aExtensions = { u"xml"_ustr, u"xsd"_ustr,  u"xsl"_ustr, u"xslt"_ustr,
                             u"ui"_ustr,  u"xcu"_ustr,  u"xcs"_ustr, u"html"_ustr,
                             u"htm"_ustr, u"xhtml"_ustr };
        aXml.aMimes = { u"application/xml"_ustr, u"text/html"_ustr };
        aXml.bXml = true;
        aList.push_back(aXml);

        Language aMarkdown;
        aMarkdown.aName = u"Markdown"_ustr;
        aMarkdown.aExtensions = { u"md"_ustr, u"markdown"_ustr };
        aMarkdown.aMimes = { u"text/markdown"_ustr };
        aMarkdown.bMarkdown = true;
        aList.push_back(aMarkdown);

        // The "key = value" family, one entry for the same reason as above.  INI
        // answers to both ";" and "#" and keeps both recognised -- its readers take
        // either -- while TOML and Java properties write "#" and only "#" is right
        // for them.
        auto aKeyValue = [](OUString aName, std::vector<OUString> aExtensions,
                            std::vector<OUString> aMimes, std::vector<OUString> aLineComments)
        {
            Language aLang;
            aLang.aName = aName;
            aLang.aExtensions = aExtensions;
            aLang.aMimes = aMimes;
            aLang.aLineComments = aLineComments;
            aLang.aQuotes = u"\"'"_ustr;
            aLang.eKeyValue = KeyValue::WordEquals;
            aLang.bSections = true;
            return aLang;
        };
        aList.push_back(aKeyValue(u"ini"_ustr, { u"ini"_ustr, u"cfg"_ustr, u"conf"_ustr },
                                  { u"text/x-ini"_ustr }, { u";"_ustr, u"#"_ustr }));
        aList.push_back(
            aKeyValue(u"TOML"_ustr, { u"toml"_ustr }, { u"text/x-toml"_ustr }, { u"#"_ustr }));
        aList.push_back(aKeyValue(u"Properties"_ustr, { u"properties"_ustr, u"desktop"_ustr },
                                  { u"text/x-java-properties"_ustr }, { u"#"_ustr }));

        Language aYaml;
        aYaml.aName = u"YAML"_ustr;
        aYaml.aExtensions = { u"yaml"_ustr, u"yml"_ustr };
        aYaml.aMimes = { u"text/yaml"_ustr };
        aYaml.aLineComments = { u"#"_ustr };
        aYaml.aQuotes = u"\"'"_ustr;
        aYaml.eKeyValue = KeyValue::StringColon;
        aYaml.aKeywords = { u"true"_ustr, u"false"_ustr, u"null"_ustr, u"yes"_ustr, u"no"_ustr,
                            u"on"_ustr,   u"off"_ustr };
        aList.push_back(aYaml);

        Language aCss;
        aCss.aName = u"CSS"_ustr;
        aCss.aExtensions = { u"css"_ustr, u"scss"_ustr, u"less"_ustr };
        aCss.aMimes = { u"text/css"_ustr };
        aCss.aLineComments = { u"//"_ustr };
        aCss.aBlockOpen = u"/*"_ustr;
        aCss.aBlockClose = u"*/"_ustr;
        aCss.aQuotes = u"\"'"_ustr;
        aCss.eKeyValue = KeyValue::WordColon;
        aList.push_back(aCss);

        Language aShell;
        aShell.aName = u"Shell Script"_ustr;
        aShell.aExtensions = { u"sh"_ustr, u"bash"_ustr, u"zsh"_ustr, u"fish"_ustr };
        aShell.aMimes = { u"text/x-shellscript"_ustr };
        aShell.aLineComments = { u"#"_ustr };
        aShell.aQuotes = u"\"'`"_ustr;
        aShell.aKeywords = { u"and"_ustr,     u"break"_ustr,  u"case"_ustr,   u"cd"_ustr,
                             u"continue"_ustr, u"do"_ustr,    u"done"_ustr,   u"elif"_ustr,
                             u"else"_ustr,    u"esac"_ustr,   u"eval"_ustr,   u"exit"_ustr,
                             u"export"_ustr,  u"fi"_ustr,     u"for"_ustr,    u"function"_ustr,
                             u"if"_ustr,      u"in"_ustr,     u"local"_ustr,  u"return"_ustr,
                             u"select"_ustr,  u"set"_ustr,    u"shift"_ustr,  u"source"_ustr,
                             u"then"_ustr,    u"trap"_ustr,   u"unset"_ustr,  u"until"_ustr,
                             u"while"_ustr };
        aList.push_back(aShell);

        Language aBatch;
        aBatch.aName = u"Batch"_ustr;
        aBatch.aExtensions = { u"bat"_ustr, u"cmd"_ustr };
        aBatch.aMimes = { u"text/x-msdos-batch"_ustr };
        aBatch.aLineComments = { u"::"_ustr };
        aBatch.aQuotes = u"\""_ustr;
        aBatch.bKeywordsCaseInsensitive = true;
        aBatch.aKeywords = { u"call"_ustr,  u"choice"_ustr, u"cls"_ustr,   u"copy"_ustr,
                             u"define"_ustr, u"del"_ustr,   u"do"_ustr,    u"echo"_ustr,
                             u"else"_ustr,  u"endlocal"_ustr, u"exit"_ustr, u"for"_ustr,
                             u"goto"_ustr,  u"if"_ustr,     u"md"_ustr,    u"pause"_ustr,
                             u"rd"_ustr,    u"rem"_ustr,    u"set"_ustr,   u"shift"_ustr,
                             u"start"_ustr };
        aList.push_back(aBatch);

        Language aSql;
        aSql.aName = u"SQL"_ustr;
        aSql.aExtensions = { u"sql"_ustr };
        aSql.aMimes = { u"text/x-sql"_ustr };
        aSql.aLineComments = { u"--"_ustr };
        aSql.aBlockOpen = u"/*"_ustr;
        aSql.aBlockClose = u"*/"_ustr;
        aSql.aQuotes = u"\"'"_ustr;
        aSql.bKeywordsCaseInsensitive = true;
        aSql.aKeywords = { u"alter"_ustr,  u"and"_ustr,     u"as"_ustr,      u"begin"_ustr,
                           u"by"_ustr,    u"commit"_ustr,   u"create"_ustr,  u"delete"_ustr,
                           u"desc"_ustr,  u"distinct"_ustr, u"drop"_ustr,    u"end"_ustr,
                           u"exec"_ustr,  u"exists"_ustr,   u"foreign"_ustr, u"from"_ustr,
                           u"grant"_ustr, u"group"_ustr,    u"having"_ustr,  u"in"_ustr,
                           u"index"_ustr, u"insert"_ustr,   u"into"_ustr,    u"join"_ustr,
                           u"key"_ustr,   u"left"_ustr,     u"like"_ustr,    u"limit"_ustr,
                           u"not"_ustr,   u"on"_ustr,       u"or"_ustr,      u"order"_ustr,
                           u"primary"_ustr, u"references"_ustr, u"rollback"_ustr, u"select"_ustr,
                           u"set"_ustr,   u"table"_ustr,    u"then"_ustr,    u"truncate"_ustr,
                           u"union"_ustr, u"unique"_ustr,   u"update"_ustr,  u"values"_ustr,
                           u"view"_ustr,  u"where"_ustr,    u"with"_ustr };
        aSql.aTypes = { u"bigint"_ustr,  u"blob"_ustr,   u"char"_ustr,    u"date"_ustr,
                        u"datetime"_ustr, u"decimal"_ustr, u"float"_ustr,  u"int"_ustr,
                        u"integer"_ustr, u"numeric"_ustr, u"real"_ustr,    u"serial"_ustr,
                        u"smallint"_ustr, u"text"_ustr,   u"time"_ustr,    u"varchar"_ustr };
        aList.push_back(aSql);

        return aList;
    }();
    return aTable;
}

OUString ExtensionOf(const OUString& rUrl)
{
    OUString aName = rUrl.copy(rUrl.lastIndexOf('/') + 1);
    const sal_Int32 nQuery = aName.indexOf(u'?');
    if (nQuery != -1)
        aName = aName.copy(0, nQuery);
    const sal_Int32 nDot = aName.lastIndexOf('.');
    if (nDot == -1)
        return {};
    return aName.copy(nDot + 1).toAsciiLowerCase();
}

/// The language of a file name, which is what the table knows a document by when
/// the document itself has nothing to say.
const Language* LangOfUrl(const OUString& rUrl)
{
    const OUString aExtension = ExtensionOf(rUrl);
    if (aExtension.isEmpty())
        return nullptr;
    for (const Language& rLang : Table())
        if (std::find(rLang.aExtensions.begin(), rLang.aExtensions.end(), aExtension)
            != rLang.aExtensions.end())
            return &rLang;
    return nullptr;
}

/// The language of a MIME type -- which is how a language the user chose under
/// Syntax reaches the text.  The document answers with it (XTextDocument's
/// ForcedMimeType is folded into its MimeType), the token controller picks this
/// provider by it, and the colouring here follows it.
const Language* LangOfMime(const OUString& rMimeType)
{
    if (rMimeType.isEmpty())
        return nullptr;
    for (const Language& rLang : Table())
        if (std::find(rLang.aMimes.begin(), rLang.aMimes.end(), rMimeType)
            != rLang.aMimes.end())
            return &rLang;
    return nullptr;
}

/// The MIME type an open document says it is; empty when it is not open.  Asked
/// of the document manager rather than remembered here: the choice of a language
/// belongs to the document, so that a menu, a session and a highlighting thread
/// all see the same one answer.  Called on the controller's worker thread, which
/// is what the document manager's own lock is for.
OUString MimeTypeOf(const OUString& rUrl)
{
    try
    {
        const auto xDocument
            = css::code::document::theDocumentManager::get(
                  comphelper::getProcessComponentContext())
                  ->getDocument(rUrl);
        return xDocument.is() ? xDocument->getMimeType() : OUString();
    }
    catch (const css::uno::Exception&)
    {
        return OUString();
    }
}

/// The language of a document: what it says it is first, then what its name
/// says.  The table's two lists agree, so the second only matters for a document
/// that cannot be asked -- and it is the first that makes a language chosen by
/// hand colour a file whose name says something else.
const Language* LangOfDocument(const OUString& rUrl)
{
    if (const Language* pLang = LangOfMime(MimeTypeOf(rUrl)))
        return pLang;
    return LangOfUrl(rUrl);
}

/// Past this the machine stops rather than think: a text this big is not read
/// for its colours, and the worker thread that was asked for them has better
/// things to do.
constexpr sal_Int32 MaxColouredLength = 8 * 1024 * 1024;

class LexicalProvider final : public cppu::WeakImplHelper<XSemanticTokenProvider>
{
public:
    OUString SAL_CALL getName() override { return u"scribe-lexical"_ustr; }

    css::uno::Sequence<OUString> SAL_CALL getSupportedMimeTypes() override
    {
        return comphelper::containerToSequence(KnownMimeTypes());
    }

    SemanticTokens SAL_CALL provideSemanticTokens(const OUString& rUrl, const OUString& rText,
                                                  sal_Int32 nVersion) override
    {
        SemanticTokens aResult;
        aResult.Version = nVersion;
        const Language* pLang = LangOfDocument(rUrl);
        if (!pLang || rText.getLength() > MaxColouredLength)
            return aResult; // no tokens: the editor draws the text as it is

        TokenSink aSink;
        Tokenize(rText, *pLang, aSink);
        aResult.Tokens = comphelper::containerToSequence(aSink.maTokens);
        return aResult;
    }
};

} // namespace

css::uno::Reference<XSemanticTokenProvider> createLexicalTokenProvider()
{
    return css::uno::Reference<XSemanticTokenProvider>(new LexicalProvider);
}

std::vector<LanguageInfo> KnownLanguages()
{
    std::vector<LanguageInfo> aList;
    aList.reserve(Table().size());
    for (const Language& rLang : Table())
    {
        if (rLang.aMimes.empty())
            continue; // nothing to ask the document with, so nothing to choose
        aList.push_back({ rLang.aName, rLang.aMimes.front() });
    }
    std::sort(aList.begin(), aList.end(),
              [](const LanguageInfo& rLeft, const LanguageInfo& rRight)
              { return rLeft.aName.compareTo(rRight.aName) < 0; });
    return aList;
}

OUString LanguageNameOf(const OUString& rUrl, const OUString& rMimeType)
{
    const Language* pLang = LangOfMime(rMimeType);
    if (!pLang)
        pLang = LangOfUrl(rUrl);
    return pLang ? pLang->aName : u"Plain Text"_ustr;
}

std::vector<OUString> LineCommentMarksOf(const OUString& rUrl, const OUString& rMimeType)
{
    const Language* pLang = LangOfMime(rMimeType);
    if (!pLang)
        pLang = LangOfUrl(rUrl);
    // The editor of a language the table has nothing to say about is left with the
    // file name to guess from, which is what it did before the table was asked.
    return pLang ? pLang->aLineComments : std::vector<OUString>();
}

std::vector<OUString> KnownMimeTypes()
{
    std::vector<OUString> aAll;
    for (const Language& rLang : Table())
        aAll.insert(aAll.end(), rLang.aMimes.begin(), rLang.aMimes.end());
    std::sort(aAll.begin(), aAll.end());
    aAll.erase(std::unique(aAll.begin(), aAll.end()), aAll.end());
    return aAll;
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
