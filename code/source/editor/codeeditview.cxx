/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "codeeditview.hxx"

#include <com/sun/star/code/complete/CompletionRequest.hpp>
#include <com/sun/star/code/complete/CompletionResult.hpp>
#include <com/sun/star/code/complete/SignatureHelp.hpp>
#include <com/sun/star/code/complete/XCompletionController.hpp>
#include <com/sun/star/code/complete/theCompletionController.hpp>
#include <com/sun/star/code/debug/Breakpoint.hpp>
#include <com/sun/star/code/debug/XDebugManager.hpp>
#include <com/sun/star/code/debug/theDebugManager.hpp>
#include <cppuhelper/implbase.hxx>
#include <com/sun/star/code/syntax/ParseResult.hpp>
#include <com/sun/star/code/syntax/XSyntaxAnalyzer.hpp>
#include <com/sun/star/code/syntax/XSyntaxAnalyzers.hpp>
#include <com/sun/star/code/syntax/theSyntaxAnalyzers.hpp>
#include <osl/file.hxx>
// The case mapping of ChangeCase, and the same library the encoding reader of
// this module already asks what a file's bytes are (code/source/services/
// encoding.cxx).  u_strToUpper/u_strToLower come with ustring.h, u_isupper and
// U16_NEXT with uchar.h.
#include <unicode/regex.h>
#include <unicode/uchar.h>
#include <unicode/unistr.h>
#include <unicode/ustring.h>
#include "../uibridge.hxx"

#include <com/sun/star/code/semantic/SemanticTokenKind.hpp>
#include <com/sun/star/code/semantic/SemanticTokenModifiers.hpp>
#include <com/sun/star/code/semantic/SemanticTokens.hpp>
#include <com/sun/star/code/semantic/XSemanticTokenController.hpp>
#include <com/sun/star/code/semantic/theSemanticTokenController.hpp>
#include <comphelper/processfactory.hxx>
#include <rtl/character.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>
#include <com/sun/star/datatransfer/DataFlavor.hpp>
#include <com/sun/star/datatransfer/XTransferable.hpp>
#include <com/sun/star/datatransfer/clipboard/XClipboard.hpp>
#include <sfx2/viewsh.hxx>
#include <basegfx/polygon/b2dpolygon.hxx>
#include <basegfx/polygon/b2dpolygontools.hxx>
#include <basegfx/polygon/b2dpolypolygon.hxx>
#include <vcl/commandevent.hxx>
#include <vcl/rendercontext/AntialiasingFlags.hxx>
#include <vcl/event.hxx>
#include "../settings.hxx"
#include <vcl/keycodes.hxx>
#include <vcl/unohelp2.hxx>
#include <vcl/ptrstyle.hxx>
#include <vcl/settings.hxx>
#include <vcl/svapp.hxx>
#include <vcl/weld/Builder.hxx>
#include <vcl/weld/Dialog.hxx>
#include <vcl/weld/Entry.hxx>
#include <vcl/weld/Scrollbar.hxx>
#include <vcl/weld/ScrolledWindow.hxx>
#include <vcl/vclenum.hxx>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <thread>

using namespace css;
using namespace css::code::semantic;

namespace code
{
namespace
{
// The user's Tools > Options settings (settings.hxx): one
// set for every editor of the process, reloaded by CodeEditView::LoadSettings().
sal_Int32 TabWidth = 4;
bool InsertSpaces = true;
bool LineNumbers = true;
sal_Int32 FoldGuideStyle = VisualSettings::FoldGuidesUnderSymbol;
sal_Int32 CurrentLineHighlight = VisualSettings::CurrentLineBorder;
bool AutoIndent = true;
bool IndentAfterBrace = true;
bool CaretBlink = true;
sal_Int32 CaretBlinkMs = 530;
OUString FontName = u"monospace"_ustr;
sal_Int32 FontSize = 0;
constexpr tools::Long Padding = 6; // around the line numbers, and before the text

struct Palette
{
    Color aText, aKeyword, aComment, aString, aNumber, aPreprocessor, aType, aFunction, aVariable,
        aNamespace, aMember, aOperator;
};

// The colours of the usual light and dark editor themes; later the user's own
// (the style table the plan names) takes their place.
Palette PaletteFor(bool bDark)
{
    if (bDark)
        return { COL_WHITE,         Color(0x56, 0x9C, 0xD6), Color(0x6A, 0x99, 0x55),
                 Color(0xCE, 0x91, 0x78), Color(0xB5, 0xCE, 0xA8), Color(0xC5, 0x86, 0xC0),
                 Color(0x4E, 0xC9, 0xB0), Color(0xDC, 0xDC, 0xAA), Color(0x9C, 0xDC, 0xFE),
                 Color(0x4E, 0xC9, 0xB0), Color(0x9C, 0xDC, 0xFE), Color(0xD4, 0xD4, 0xD4) };
    return { COL_BLACK,          Color(0x00, 0x00, 0xFF), Color(0x00, 0x80, 0x00),
             Color(0xA3, 0x15, 0x15), Color(0x09, 0x86, 0x58), Color(0xAF, 0x00, 0xDB),
             Color(0x26, 0x7F, 0x99), Color(0x79, 0x5E, 0x26), Color(0x00, 0x10, 0x80),
             Color(0x26, 0x7F, 0x99), Color(0x00, 0x10, 0x80), Color(0x40, 0x40, 0x40) };
}

Color ColorOf(const Palette& rPalette, const SemanticToken& rToken)
{
    switch (rToken.Kind)
    {
        case SemanticTokenKind_KEYWORD:
            return rPalette.aKeyword;
        case SemanticTokenKind_COMMENT:
            return rPalette.aComment;
        case SemanticTokenKind_STRING:
            return rPalette.aString;
        case SemanticTokenKind_NUMBER:
            return rPalette.aNumber;
        case SemanticTokenKind_OPERATOR:
            return rPalette.aOperator;
        case SemanticTokenKind_PREPROCESSOR:
        case SemanticTokenKind_MACRO:
            return rPalette.aPreprocessor;
        case SemanticTokenKind_NAMESPACE:
            return rPalette.aNamespace;
        case SemanticTokenKind_TYPE:
        case SemanticTokenKind_CLASS:
        case SemanticTokenKind_STRUCT:
        case SemanticTokenKind_ENUM:
        case SemanticTokenKind_INTERFACE:
        case SemanticTokenKind_TYPE_PARAMETER:
            return rPalette.aType;
        case SemanticTokenKind_FUNCTION:
        case SemanticTokenKind_METHOD:
            return rPalette.aFunction;
        case SemanticTokenKind_ENUM_MEMBER:
        case SemanticTokenKind_PROPERTY:
            return rPalette.aMember;
        case SemanticTokenKind_VARIABLE:
        case SemanticTokenKind_PARAMETER:
        case SemanticTokenKind_LABEL:
            return rPalette.aVariable;
    }
    return rPalette.aText;
}

struct FoldSpan
{
    sal_Int32 nStart = 0;
    sal_Int32 nEnd = 0;
};

sal_Int32 IndentWidthOf(const OUString& rLine, sal_Int32 nTabWidth)
{
    sal_Int32 nWidth = 0;
    for (sal_Int32 i = 0; i < rLine.getLength(); ++i)
    {
        if (rLine[i] == ' ')
            ++nWidth;
        else if (rLine[i] == '\t')
            nWidth += nTabWidth - nWidth % nTabWidth;
        else
            break;
    }
    return nWidth;
}

bool StartsWithClosingToken(const OUString& rLine)
{
    const OUString aTrimmed = rLine.trim();
    return aTrimmed.startsWith("}") || aTrimmed.startsWith("]") || aTrimmed.startsWith(")")
           || aTrimmed.startsWith("</");
}

bool IsIniSectionHeader(const OUString& rLine)
{
    const OUString aTrimmed = rLine.trim();
    if (aTrimmed.getLength() < 2 || aTrimmed[0] != '[')
        return false;
    const sal_Int32 nClose = aTrimmed.indexOf(']');
    return nClose != -1 && aTrimmed.copy(nClose + 1).trim().isEmpty();
}

OUString XmlTagNameOf(const OUString& rLine, bool bClosing)
{
    const OUString aTrimmed = rLine.trim();
    if (!aTrimmed.startsWith("<"))
        return {};
    sal_Int32 nStart = 1;
    if (bClosing)
    {
        if (!aTrimmed.startsWith("</"))
            return {};
        nStart = 2;
    }
    else
    {
        if (aTrimmed.startsWith("</") || aTrimmed.startsWith("<!") || aTrimmed.startsWith("<?"))
            return {};
        const sal_Int32 nClose = aTrimmed.indexOf('>');
        if (nClose == -1)
            return {};
        if (nClose > 0 && aTrimmed[nClose - 1] == '/')
            return {};
    }
    sal_Int32 nEnd = nStart;
    while (nEnd < aTrimmed.getLength())
    {
        const sal_Unicode c = aTrimmed[nEnd];
        if (c == '>' || c == '/' || c == ' ' || c == '\t' || c == '\r' || c == '\n')
            break;
        ++nEnd;
    }
    return nEnd > nStart ? aTrimmed.copy(nStart, nEnd - nStart) : OUString();
}

bool IsEmptyXmlElementPair(const OUString& rOpenLine, const OUString& rCloseLine)
{
    const OUString aOpen = XmlTagNameOf(rOpenLine, false);
    return !aOpen.isEmpty() && aOpen == XmlTagNameOf(rCloseLine, true);
}

/// The blocks that can be folded: a brace pair opening on one line and closing
/// on a later one, a line whose following lines are indented further, or in an
/// INI file a [section] through the last non-empty line before the next one.
/// The first two are one list because a line with a brace pair spans the block's
/// closing brace while indentation alone stops before a closing token, which the
/// brace and the closing-token-extension rule of the indentation scan take care
/// of.  Braces in strings, characters and comments do not count.
std::vector<FoldSpan> ComputeFolds(
    const std::vector<OUString>& rLines, const std::vector<OUString>& rLineComments,
    sal_Int32 nTabWidth,
    std::vector<std::vector<std::pair<sal_Int32, sal_Int32>>>* pProtected,
    bool bIniSections)
{
    const sal_Int32 nLines = static_cast<sal_Int32>(rLines.size());
    std::vector<FoldSpan> aResult;
    if (pProtected)
        pProtected->assign(nLines, {});
    if (nLines == 0)
        return aResult;

    auto AddProtected = [&](sal_Int32 nLine, sal_Int32 nStart, sal_Int32 nEnd)
    {
        if (!pProtected || nEnd <= nStart || nLine < 0 || nLine >= nLines)
            return;
        auto& rRanges = (*pProtected)[nLine];
        if (!rRanges.empty() && rRanges.back().second >= nStart)
            rRanges.back().second = std::max(rRanges.back().second, nEnd);
        else
            rRanges.emplace_back(nStart, nEnd);
    };

    std::vector<sal_Int32> aBraceEnd(nLines, -1);
    std::vector<sal_Int32> aBraceStack;
    bool bBlockComment = false;
    enum class Quote
    {
        None,
        Single,
        Double,
        Backtick,
        TripleSingle,
        TripleDouble
    };
    Quote eQuote = Quote::None;

    for (sal_Int32 nLine = 0; nLine < nLines; ++nLine)
    {
        const OUString& rLine = rLines[nLine];
        const sal_Int32 nLen = rLine.getLength();
        sal_Int32 i = 0;
        sal_Int32 nProtectedStart = -1;
        auto FlushProtected = [&](sal_Int32 nEnd)
        {
            if (nProtectedStart >= 0)
            {
                AddProtected(nLine, nProtectedStart, nEnd);
                nProtectedStart = -1;
            }
        };

        while (i < nLen)
        {
            if (bBlockComment)
            {
                if (nProtectedStart < 0)
                    nProtectedStart = 0;
                if (rLine[i] == '*' && i + 1 < nLen && rLine[i + 1] == '/')
                {
                    bBlockComment = false;
                    i += 2;
                    FlushProtected(i);
                }
                else
                    ++i;
                continue;
            }
            const sal_Unicode c = rLine[i];
            if (eQuote != Quote::None)
            {
                if (nProtectedStart < 0)
                    nProtectedStart = 0;
                const sal_Unicode cQuote = eQuote == Quote::Single || eQuote == Quote::TripleSingle
                                               ? '\''
                                           : eQuote == Quote::Double || eQuote == Quote::TripleDouble
                                               ? '"'
                                               : '`';
                if ((eQuote == Quote::TripleSingle || eQuote == Quote::TripleDouble)
                    && c == cQuote && i + 2 < nLen && rLine[i + 1] == cQuote
                    && rLine[i + 2] == cQuote)
                {
                    eQuote = Quote::None;
                    i += 3;
                    FlushProtected(i);
                    continue;
                }
                if (c == '\\'
                    && (eQuote == Quote::Single || eQuote == Quote::Double
                        || eQuote == Quote::Backtick))
                {
                    i += 2;
                    continue;
                }
                if (c == cQuote && eQuote != Quote::TripleSingle
                    && eQuote != Quote::TripleDouble)
                {
                    eQuote = Quote::None;
                    ++i;
                    FlushProtected(i);
                    continue;
                }
                ++i;
                continue;
            }

            bool bLineComment = false;
            for (const OUString& rMark : rLineComments)
                if (!rMark.isEmpty() && rLine.match(rMark, i))
                {
                    bLineComment = true;
                    break;
                }
            if (bLineComment)
            {
                AddProtected(nLine, i, nLen);
                break;
            }
            if (c == '/' && i + 1 < nLen && rLine[i + 1] == '*')
            {
                bBlockComment = true;
                nProtectedStart = i;
                i += 2;
                continue;
            }
            if (c == '"' && i + 2 < nLen && rLine[i + 1] == '"' && rLine[i + 2] == '"')
            {
                eQuote = Quote::TripleDouble;
                nProtectedStart = i;
                i += 3;
                continue;
            }
            if (c == '\'' && i + 2 < nLen && rLine[i + 1] == '\'' && rLine[i + 2] == '\'')
            {
                eQuote = Quote::TripleSingle;
                nProtectedStart = i;
                i += 3;
                continue;
            }
            // an apostrophe or C++14 digit separator is not a character literal
            if (c == '\'' && i > 0
                && (rtl::isAsciiAlphanumeric(rLine[i - 1]) || rLine[i - 1] == '_'))
            {
                ++i;
                continue;
            }
            if (c == '"' || c == '\'' || c == '`')
            {
                eQuote = c == '"' ? Quote::Double : c == '\'' ? Quote::Single : Quote::Backtick;
                nProtectedStart = i;
                ++i;
                continue;
            }
            if (c == '{')
                aBraceStack.push_back(nLine);
            else if (c == '}')
            {
                if (!aBraceStack.empty())
                {
                    const sal_Int32 nOpen = aBraceStack.back();
                    aBraceStack.pop_back();
                    if (nOpen < nLine)
                        aBraceEnd[nOpen] = std::max(aBraceEnd[nOpen], nLine);
                }
            }
            ++i;
        }
        if (nProtectedStart >= 0)
            FlushProtected(nLen);
        // Single-line quotes do not continue without a backslash at the end;
        // keeping one open over a stray apostrophe would hide every brace below.
        if ((eQuote == Quote::Single || eQuote == Quote::Double)
            && (nLen == 0 || rLine[nLen - 1] != '\\'))
            eQuote = Quote::None;
    }

    if (bIniSections)
    {
        sal_Int32 nHeader = -1;
        auto CloseSectionAt = [&](sal_Int32 nLimit)
        {
            if (nHeader < 0)
                return;
            sal_Int32 nLast = nLimit - 1;
            while (nLast > nHeader && rLines[nLast].trim().isEmpty())
                --nLast;
            if (nLast > nHeader)
                aResult.push_back({ nHeader, nLast });
        };
        for (sal_Int32 nLine = 0; nLine < nLines; ++nLine)
        {
            if (!IsIniSectionHeader(rLines[nLine]))
                continue;
            CloseSectionAt(nLine);
            nHeader = nLine;
        }
        CloseSectionAt(nLines);
        return aResult;
    }

    if (nLines < 2)
        return aResult;

    std::vector<sal_Int32> aIndentEnd(nLines, -1);
    for (sal_Int32 nLine = 0; nLine < nLines; ++nLine)
    {
        if (rLines[nLine].trim().isEmpty())
            continue;
        const sal_Int32 nIndent = IndentWidthOf(rLines[nLine], nTabWidth);
        sal_Int32 nNext = nLine + 1;
        while (nNext < nLines && rLines[nNext].trim().isEmpty())
            ++nNext;
        if (nNext >= nLines)
            continue;
        if (IndentWidthOf(rLines[nNext], nTabWidth) <= nIndent)
        {
            // An empty multi-line element has no indented body to start an
            // indentation fold, but its own closing tag still makes a block.
            if (IsEmptyXmlElementPair(rLines[nLine], rLines[nNext]))
                aIndentEnd[nLine] = nNext;
            continue;
        }
        sal_Int32 nLast = nNext;
        for (sal_Int32 nScan = nNext + 1; nScan < nLines; ++nScan)
        {
            if (rLines[nScan].trim().isEmpty())
                continue;
            if (IndentWidthOf(rLines[nScan], nTabWidth) <= nIndent)
                break;
            nLast = nScan;
        }
        for (sal_Int32 nScan = nLast + 1; nScan < nLines; ++nScan)
        {
            if (rLines[nScan].trim().isEmpty())
                continue;
            if (StartsWithClosingToken(rLines[nScan]))
                nLast = nScan;
            break;
        }
        if (nLast > nLine)
            aIndentEnd[nLine] = nLast;
    }

    for (sal_Int32 nLine = 0; nLine < nLines; ++nLine)
    {
        const sal_Int32 nEnd = aBraceEnd[nLine] > nLine ? aBraceEnd[nLine] : aIndentEnd[nLine];
        if (nEnd > nLine)
            aResult.push_back({ nLine, nEnd });
    }
    return aResult;
}
}

// What the threads that ask the services leave for the main thread.
struct CodeEditView::Async
{
    std::mutex aMutex;
    bool bDiagRunning = false;
    bool bDiag = false;
    sal_Int32 nDiagVersion = -1;
    std::vector<Diagnostic> aDiag;
    bool bComp = false;
    sal_uInt64 nCompTicket = 0;
    Position aCompStart;
    css::code::complete::CompletionResult aComp;
    bool bSig = false;
    sal_uInt64 nSigTicket = 0;
    Position aSigParen;
    css::code::complete::SignatureHelp aSig;
};

namespace
{
// Hears the debug manager's breakpoint list change, on any thread.
class BreakpointsListener final : public cppu::WeakImplHelper<css::code::debug::XBreakpointListener>
{
public:
    explicit BreakpointsListener(std::shared_ptr<UiNotifier> xNotifier)
        : m_xNotifier(std::move(xNotifier))
    {
    }
    void SAL_CALL breakpointsChanged() override { m_xNotifier->Notify(); }
    void SAL_CALL executionPointChanged() override { m_xNotifier->Notify(); }
    void SAL_CALL disposing(const css::lang::EventObject&) override {}

private:
    std::shared_ptr<UiNotifier> m_xNotifier;
};

// the file a URL names, to compare URLs that are spelled differently
OUString PathOf(const OUString& rUrl)
{
    OUString aPath;
    if (osl::FileBase::getSystemPathFromFileURL(rUrl, aPath) != osl::FileBase::E_None)
        return rUrl;
    return aPath;
}
}

CodeEditView::CodeEditView(weld::Builder& rBuilder,
                           uno::Reference<css::code::document::XTextDocument> xDocument)
    : m_xDocument(std::move(xDocument))
    // the view scrolls itself: the window only holds the bars
    , m_xScroll(rBuilder.weld_scrolled_window(u"EditorDocumentContent"_ustr, true))
    // the status area under the editor has the horizontal bar
    , m_xHScroll(rBuilder.weld_scrollbar(u"hscroll"_ustr))
    , m_aBlink("code::CodeEditView caret blink")
    , m_xAsync(std::make_shared<Async>())
    , m_aDiagnosticsTimer("code::CodeEditView diagnostics")
{
    m_xNotifier = std::make_shared<UiNotifier>([this] { ApplyAsync(); });
    m_xBreakpointNotifier = std::make_shared<UiNotifier>([this] { ReadBreakpoints(); });
    try
    {
        m_xBreakpointListener = new BreakpointsListener(m_xBreakpointNotifier);
        css::code::debug::theDebugManager::get(comphelper::getProcessComponentContext())
            ->addBreakpointListener(m_xBreakpointListener);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "no breakpoints in the editor: " << rException.Message);
        m_xBreakpointListener.clear();
    }
    ReadBreakpoints();
    m_aDiagnosticsTimer.SetTimeout(600);
    m_aDiagnosticsTimer.SetInvokeHandler(LINK(this, CodeEditView, DiagnosticsTimerHdl));
    m_aBlink.SetInvokeHandler(LINK(this, CodeEditView, BlinkHdl));
    m_xScroll->connect_vadjustment_value_changed(LINK(this, CodeEditView, ScrollHdl));
    m_xScroll->connect_hadjustment_value_changed(LINK(this, CodeEditView, ScrollHdl));
    if (m_xHScroll)
    {
        m_xScroll->set_hpolicy(VclPolicyType::NEVER);
        m_xHScroll->connect_adjustment_value_changed(LINK(this, CodeEditView, HScrollHdl));
    }
    m_xDrawing = std::make_unique<weld::CustomWeld>(rBuilder, u"editview"_ustr, *this);
    LoadSettings();
    m_aBlink.SetTimeout(CaretBlinkMs);
    Refresh();
}

CodeEditView::~CodeEditView()
{
    m_aBlink.Stop();
    m_aDiagnosticsTimer.Stop();
    m_xNotifier->Detach();
    m_xBreakpointNotifier->Detach();
    if (m_xBreakpointListener.is())
    {
        try
        {
            css::code::debug::theDebugManager::get(comphelper::getProcessComponentContext())
                ->removeBreakpointListener(m_xBreakpointListener);
        }
        catch (const uno::Exception&)
        {
        }
    }
}

// ---- breakpoints ------------------------------------------------------------

// The red dots live in a strip left of the line numbers.
tools::Long CodeEditView::MarginWidth() const
{
    return m_bBreakpointArea ? m_nLineHeight : 0;
}

tools::Long CodeEditView::FoldMarginWidth() const
{
    return m_bFoldingEnabled ? m_nLineHeight : 0;
}

double CodeEditView::FoldArm() const
{
    return std::max<double>(2.5, m_nLineHeight / 5.0) * 1.2;
}

double CodeEditView::FoldGuideGap() const
{
    return std::max<double>(2.0, m_nLineHeight / 8.0);
}

double CodeEditView::FoldTickLength() const
{
    return std::max<double>(3.0, FoldMarginWidth() / 3.0);
}

void CodeEditView::SetBreakpointArea(bool bShow)
{
    if (m_bBreakpointArea == bShow)
        return;
    m_bBreakpointArea = bShow;
    // ReadBreakpoints empties the dots and the stopped-line mark when the strip is
    // gone and reads them back when it comes, so this is the one call both ways.
    ReadBreakpoints();
}

void CodeEditView::ReadBreakpoints()
{
    m_aBreakpoints.clear();
    m_nExecutionLine = -1;
    if (!m_bBreakpointArea)
        return; // nowhere to draw them and no question they would answer
    try
    {
        auto xManager = css::code::debug::theDebugManager::get(comphelper::getProcessComponentContext());
        const OUString aUrl = m_xDocument->getUrl();
        for (const auto& rBreakpoint : xManager->getBreakpoints())
            if (rBreakpoint.Url == aUrl)
                m_aBreakpoints.push_back({ rBreakpoint.Line, bool(rBreakpoint.Enabled) });
        OUString aStoppedUrl;
        sal_Int32 nStoppedLine = 0;
        if (xManager->getExecutionPoint(aStoppedUrl, nStoppedLine) && aStoppedUrl == aUrl)
            m_nExecutionLine = nStoppedLine;
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot read the breakpoints: " << rException.Message);
    }
    if (GetDrawingArea())
        Invalidate();
}

void CodeEditView::ToggleBreakpointAt(sal_Int32 nLine)
{
    try
    {
        css::code::debug::theDebugManager::get(comphelper::getProcessComponentContext())
            ->toggleBreakpoint(m_xDocument->getUrl(), nLine);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot toggle the breakpoint: " << rException.Message);
    }
}

void CodeEditView::LoadSettings()
{
    const BehaviorSettings aBehavior = Settings::GetBehavior();
    TabWidth = aBehavior.nTabWidth;
    InsertSpaces = aBehavior.bInsertSpaces;
    AutoIndent = aBehavior.bAutoIndent;
    IndentAfterBrace = aBehavior.bIndentAfterBrace;
    const VisualSettings aVisual = Settings::GetVisual();
    LineNumbers = aVisual.bLineNumbers;
    FoldGuideStyle = aVisual.nFoldGuides;
    CurrentLineHighlight = aVisual.nCurrentLine;
    CaretBlink = aVisual.bCaretBlink;
    CaretBlinkMs = aVisual.nCaretBlinkMs;
    FontName = aVisual.aFontName;
    FontSize = aVisual.nFontSize;
}

void CodeEditView::SettingsChanged()
{
    LoadSettings();
    m_aBlink.SetTimeout(CaretBlinkMs);
    if (m_bFoldingEnabled)
    {
        RebuildFolds();
        RebuildVisibleLines();
        ClampCaretToVisible();
    }
    CaretMoved();
    m_bFontMeasured = false;
    if (GetDrawingArea())
    {
        ConfigureScrollBars();
        Invalidate();
    }
}

void CodeEditView::SetDrawingArea(weld::DrawingArea* pDrawingArea)
{
    weld::CustomWidgetController::SetDrawingArea(pDrawingArea);
    pDrawingArea->set_cursor(PointerStyle::Text);
    pDrawingArea->get_ref_device().SetBackground(
        Application::GetSettings().GetStyleSettings().GetFieldColor());
}

void CodeEditView::MeasureFont(vcl::RenderContext& rRenderContext)
{
    if (m_bFontMeasured)
        return;
    m_aFont = Application::GetSettings().GetStyleSettings().GetFieldFont();
    m_aFont.SetFamilyName(FontName);
    m_aFont.SetPitch(PITCH_FIXED);
    // The height the platform put on the system's fonts is points, not pixels:
    // gtk3's pango_to_vcl takes pango's size, qt's toVclFont takes
    // QFontInfo::pointSize, and Windows' ImplSalLogFontToFontW divides the pixel
    // height by LOGPIXELSY and multiplies it by 72.  This window's device has its
    // map mode off, so a height given to it is pixels, and reading the system's
    // points as those pixels drew the text DPI/72 times too small -- the 9 point
    // field font of a Plasma desktop came out 9 pixels tall at 144 dpi, half the
    // 18 pixel text the toolkit drew around it.  The size the user set was always
    // in points, so both answers go through the same conversion.
    const sal_Int32 nPoints = FontSize > 0 ? FontSize : m_aFont.GetFontHeight();
    if (nPoints > 0)
        m_aFont.SetFontSize(Size(0, std::max<tools::Long>(
                                        1, nPoints * rRenderContext.GetDPIY() / 72)));
    if (m_nZoom != 100)
        m_aFont.SetFontSize(
            Size(0, std::max<tools::Long>(1, m_aFont.GetFontHeight() * m_nZoom / 100)));
    rRenderContext.SetFont(m_aFont);
    m_nCharWidth = std::max<tools::Long>(1, rRenderContext.GetTextWidth(u"0000000000"_ustr) / 10);
    m_nLineHeight = std::max<tools::Long>(1, rRenderContext.GetTextHeight() + 2);
    m_bFontMeasured = true;
}

OUString CodeEditView::ExpandTabs(const OUString& rLine)
{
    if (rLine.indexOf('\t') < 0)
        return rLine;
    OUStringBuffer aResult;
    sal_Int32 nColumn = 0;
    for (sal_Int32 i = 0; i < rLine.getLength(); ++i)
    {
        if (rLine[i] == '\t')
        {
            const sal_Int32 nSpaces = TabWidth - nColumn % TabWidth;
            for (sal_Int32 n = 0; n < nSpaces; ++n)
                aResult.append(' ');
            nColumn += nSpaces;
        }
        else
        {
            aResult.append(rLine[i]);
            ++nColumn;
        }
    }
    return aResult.makeStringAndClear();
}

sal_Int32 CodeEditView::VisualColumn(const OUString& rLine, sal_Int32 nColumn)
{
    sal_Int32 nVisual = 0;
    for (sal_Int32 i = 0; i < nColumn && i < rLine.getLength(); ++i)
        nVisual += rLine[i] == '\t' ? TabWidth - nVisual % TabWidth : 1;
    // a column beyond the line's end is that many cells further
    if (nColumn > rLine.getLength())
        nVisual += nColumn - rLine.getLength();
    return nVisual;
}

sal_Int32 CodeEditView::ColumnOfVisual(const OUString& rLine, sal_Int32 nVisual)
{
    sal_Int32 nCell = 0;
    for (sal_Int32 i = 0; i < rLine.getLength(); ++i)
    {
        const sal_Int32 nWidth = rLine[i] == '\t' ? TabWidth - nCell % TabWidth : 1;
        if (nVisual < nCell + (nWidth + 1) / 2)
            return i;
        nCell += nWidth;
    }
    return rLine.getLength();
}

// ---- the text -------------------------------------------------------------

void CodeEditView::Refresh()
{
    OUString aText;
    SemanticTokens aTokens;
    sal_Int32 nVersion = -1;
    try
    {
        aText = m_xDocument->getText();
        nVersion = m_xDocument->getVersion();
        aTokens = theSemanticTokenController::get(comphelper::getProcessComponentContext())
                      ->getSemanticTokens(m_xDocument->getUrl());
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot read the document: " << rException.Message);
    }

    m_aLines.clear();
    m_nMaxColumns = 0;
    m_nTextLength = 0;
    for (sal_Int32 nStart = 0;;)
    {
        const sal_Int32 nEol = aText.indexOf('\n', nStart);
        sal_Int32 nEnd = nEol < 0 ? aText.getLength() : nEol;
        const sal_Int32 nNext = nEol < 0 ? -1 : nEol + 1;
        if (nEnd > nStart && aText[nEnd - 1] == '\r')
            --nEnd;
        m_aLines.push_back(aText.copy(nStart, nEnd - nStart));
        m_nTextLength += nEnd - nStart;
        m_nMaxColumns = std::max(m_nMaxColumns, VisualColumn(m_aLines.back(), nEnd - nStart));
        if (nNext < 0)
            break;
        nStart = nNext;
    }
    // the break that separates each pair of lines; a file that ends in one has
    // an empty line after it, which this counts the same way the text does
    if (!m_aLines.empty())
        m_nTextLength += sal_Int32(m_aLines.size()) - 1;

    RebuildFolds();
    RebuildVisibleLines();

    // Tokens of another version of the text would colour the wrong words.  The
    // text this view has just edited itself is the exception: the tokens it
    // had, shifted by its edits (ShiftTokens), are still a good guess until the
    // analysis catches up.  After any other change the text is plain.
    if (aTokens.Version == nVersion)
    {
        m_aTokens.assign(m_aLines.size(), {});
        for (const SemanticToken& rToken : aTokens.Tokens)
            if (rToken.Start.Line >= 0 && static_cast<size_t>(rToken.Start.Line) < m_aTokens.size())
                m_aTokens[rToken.Start.Line].push_back(rToken);
        for (auto& rLine : m_aTokens)
            std::stable_sort(rLine.begin(), rLine.end(),
                             [](const SemanticToken& a, const SemanticToken& b)
                             { return a.Start.Column < b.Start.Column; });
    }
    else if (nVersion != m_nOwnVersion || m_aTokens.size() != m_aLines.size())
        m_aTokens.assign(m_aLines.size(), {});

    // somebody else changed the text: what could be undone is no longer there
    if (nVersion != m_nOwnVersion)
    {
        m_aUndo.clear();
        m_aRedo.clear();
    }

    m_aCaret = ClampPosition(m_aCaret);
    m_aAnchor = ClampPosition(m_aAnchor);
    ClampCaretToVisible();

    // what the file is like: the status area says so
    {
        sal_Int32 nCrLf = 0, nLf = 0, nCr = 0;
        for (sal_Int32 i = 0; i < aText.getLength(); ++i)
        {
            if (aText[i] == '\r')
            {
                if (i + 1 < aText.getLength() && aText[i + 1] == '\n')
                {
                    ++nCrLf;
                    ++i;
                }
                else
                    ++nCr;
            }
            else if (aText[i] == '\n')
                ++nLf;
        }
        const int nKinds = (nCrLf > 0) + (nLf > 0) + (nCr > 0);
        m_eLineEnding = nKinds > 1    ? LineEnding::Mixed
                        : nCrLf > 0   ? LineEnding::CRLF
                        : nCr > 0     ? LineEnding::CR
                                      : LineEnding::LF;

        sal_Int32 nTabbed = 0, nSpaced = 0;
        for (const OUString& rLine : m_aLines)
        {
            if (rLine.startsWith("\t"))
                ++nTabbed;
            else if (rLine.startsWith("  ")) // one blank is a comment's or an alignment
                ++nSpaced;
        }
        m_eIndent = nTabbed > 0 && nSpaced > 0 ? IndentStyle::Mixed
                    : nTabbed > 0              ? IndentStyle::Tabs
                    : nSpaced > 0              ? IndentStyle::Spaces
                    : (InsertSpaces ? IndentStyle::Spaces : IndentStyle::Tabs);
    }

    // the text is not the one the diagnostics were made for
    if (nVersion != m_nDiagnosticsVersion)
    {
        if (nVersion != m_nOwnVersion)
            m_aDiagnostics.clear();
        m_aDiagnosticsTimer.Start();
    }

    if (GetDrawingArea())
    {
        ConfigureScrollBars();
        Invalidate();
    }
    NotifyStatus();
}

OUString CodeEditView::GetText() const
{
    OUStringBuffer aText;
    for (size_t i = 0; i < m_aLines.size(); ++i)
    {
        if (i)
            aText.append('\n');
        aText.append(m_aLines[i]);
    }
    return aText.makeStringAndClear();
}

// ---- folding --------------------------------------------------------------

bool CodeEditView::IsIniDocument() const
{
    try
    {
        const OUString aForced = m_xDocument->getForcedMimeType();
        if (!aForced.isEmpty())
            return aForced == u"text/x-ini"_ustr;
        const OUString aUrl = m_xDocument->getUrl().toAsciiLowerCase();
        return aUrl.endsWith(".ini") || aUrl.endsWith(".cfg") || aUrl.endsWith(".conf");
    }
    catch (const uno::Exception&)
    {
        return false;
    }
}

std::vector<OUString> CodeEditView::CommentMarksForDocument() const
{
    if (!m_aLineCommentMarks.empty())
        return m_aLineCommentMarks;
    OUString aUrl;
    try
    {
        aUrl = m_xDocument->getUrl().toAsciiLowerCase();
    }
    catch (const uno::Exception&)
    {
    }
    const bool bHash = aUrl.endsWith(".py") || aUrl.endsWith(".sh")
                       || aUrl.endsWith(".cmake") || aUrl.endsWith("cmakelists.txt")
                       || aUrl.endsWith(".yml") || aUrl.endsWith(".yaml")
                       || aUrl.endsWith(".toml");
    return { bHash ? u"#"_ustr : u"//"_ustr };
}

void CodeEditView::SetLineCommentMarks(std::vector<OUString> aMarks)
{
    if (m_aLineCommentMarks == aMarks)
        return;
    m_aLineCommentMarks = std::move(aMarks);
    if (!m_bFoldingEnabled)
        return;
    RebuildFolds();
    RebuildVisibleLines();
    ClampCaretToVisible();
    if (GetDrawingArea())
        ConfigureScrollBars();
    Invalidate();
    CaretMoved();
}

bool CodeEditView::IsLineHidden(sal_Int32 nLine) const
{
    if (nLine < 0 || static_cast<size_t>(nLine) >= m_aLineRows.size())
        return false;
    return m_aLineRows[nLine] < 0;
}

sal_Int32 CodeEditView::RowOfLine(sal_Int32 nLine) const
{
    if (nLine < 0 || static_cast<size_t>(nLine) >= m_aLineRows.size())
        return -1;
    return m_aLineRows[nLine];
}

void CodeEditView::RebuildVisibleLines()
{
    const sal_Int32 nLines = static_cast<sal_Int32>(m_aLines.size());
    m_aVisibleLines.clear();
    m_aLineRows.assign(nLines, -1);
    if (nLines == 0)
        return;

    std::vector<bool> aHidden(nLines, false);
    if (m_bFoldingEnabled)
        for (const FoldRange& rFold : m_aFolds)
            if (rFold.bFolded)
                for (sal_Int32 nLine = std::max<sal_Int32>(0, rFold.nStart + 1);
                     nLine <= rFold.nEnd && nLine < nLines; ++nLine)
                    aHidden[nLine] = true;

    m_aVisibleLines.reserve(nLines);
    for (sal_Int32 nLine = 0; nLine < nLines; ++nLine)
    {
        if (aHidden[nLine])
            continue;
        m_aLineRows[nLine] = static_cast<sal_Int32>(m_aVisibleLines.size());
        m_aVisibleLines.push_back(nLine);
    }
}

void CodeEditView::RebuildFolds()
{
    const std::vector<sal_Int32> aWasFolded = m_aFoldedStarts;
    m_aFolds.clear();
    m_aFoldedStarts.clear();
    m_aProtectedRanges.clear();
    if (m_aLines.empty())
        return;

    const std::vector<FoldSpan> aSpans
        = ComputeFolds(m_aLines, CommentMarksForDocument(), TabWidth, &m_aProtectedRanges,
                       IsIniDocument());
    if (!m_bFoldingEnabled)
        return;
    for (const FoldSpan& rSpan : aSpans)
    {
        FoldRange aFold;
        aFold.nStart = rSpan.nStart;
        aFold.nEnd = rSpan.nEnd;
        aFold.bFolded
            = std::binary_search(aWasFolded.begin(), aWasFolded.end(), rSpan.nStart);
        if (aFold.bFolded)
            m_aFoldedStarts.push_back(rSpan.nStart);
        m_aFolds.push_back(aFold);
    }
}

void CodeEditView::ShiftFoldedStarts(const Range& rRange, const OUString& rNewText)
{
    if (!m_bFoldingEnabled || m_aFoldedStarts.empty())
        return;

    const Position aEndNew = EndOf(rRange.Start, rNewText);
    const sal_Int32 nLineDelta = aEndNew.Line - rRange.End.Line;
    sal_Int32 nNewlines = 0;
    for (sal_Int32 i = 0; i < rNewText.getLength(); ++i)
        if (rNewText[i] == '\n')
            ++nNewlines;

    std::vector<sal_Int32> aShifted;
    for (sal_Int32 nStart : m_aFoldedStarts)
    {
        if (nStart < rRange.Start.Line)
            aShifted.push_back(nStart);
        else if (nStart > rRange.End.Line)
            aShifted.push_back(nStart + nLineDelta);
        else if (nStart == rRange.Start.Line)
        {
            if (rRange.Start.Column > 0)
                aShifted.push_back(nStart);
            else if (nNewlines > 0 && rNewText.endsWith(u"\n"_ustr))
                aShifted.push_back(nStart + nNewlines);
            else if (rRange.End.Line == rRange.Start.Line && nNewlines == 0)
                aShifted.push_back(nStart);
        }
    }
    std::sort(aShifted.begin(), aShifted.end());
    aShifted.erase(std::unique(aShifted.begin(), aShifted.end()), aShifted.end());
    m_aFoldedStarts = std::move(aShifted);
}

CodeEditView::FoldRange* CodeEditView::FindFoldAtLine(sal_Int32 nLine)
{
    auto it = std::lower_bound(m_aFolds.begin(), m_aFolds.end(), nLine,
                               [](const FoldRange& rFold, sal_Int32 nLine)
                               { return rFold.nStart < nLine; });
    return it != m_aFolds.end() && it->nStart == nLine ? &*it : nullptr;
}

const CodeEditView::FoldRange* CodeEditView::FindFoldAtLine(sal_Int32 nLine) const
{
    auto it = std::lower_bound(m_aFolds.begin(), m_aFolds.end(), nLine,
                               [](const FoldRange& rFold, sal_Int32 nLine)
                               { return rFold.nStart < nLine; });
    return it != m_aFolds.end() && it->nStart == nLine ? &*it : nullptr;
}

const CodeEditView::FoldRange* CodeEditView::EnclosingFoldedFold(sal_Int32 nLine) const
{
    const FoldRange* pBest = nullptr;
    for (const FoldRange& rFold : m_aFolds)
        if (rFold.bFolded && rFold.nStart < nLine && nLine <= rFold.nEnd
            && (!pBest || rFold.nStart < pBest->nStart
                || (rFold.nStart == pBest->nStart && rFold.nEnd > pBest->nEnd)))
            pBest = &rFold;
    return pBest;
}

bool CodeEditView::MakeLineVisible(sal_Int32 nLine)
{
    bool bChanged = false;
    for (FoldRange& rFold : m_aFolds)
        if (rFold.bFolded && rFold.nStart < nLine && nLine <= rFold.nEnd)
        {
            rFold.bFolded = false;
            bChanged = true;
        }
    if (!bChanged)
        return false;
    m_aFoldedStarts.clear();
    for (const FoldRange& rFold : m_aFolds)
        if (rFold.bFolded)
            m_aFoldedStarts.push_back(rFold.nStart);
    RebuildVisibleLines();
    if (GetDrawingArea())
        ConfigureScrollBars();
    Invalidate();
    return true;
}

void CodeEditView::ClampCaretToVisible()
{
    if (!m_bFoldingEnabled || m_aLines.empty())
        return;
    auto ClampOne = [this](Position& rPosition)
    {
        rPosition = ClampPosition(rPosition);
        if (!IsLineHidden(rPosition.Line))
            return;
        if (const FoldRange* pFold = EnclosingFoldedFold(rPosition.Line))
        {
            rPosition.Line = pFold->nStart;
            rPosition.Column = std::min(rPosition.Column, m_aLines[rPosition.Line].getLength());
        }
    };
    ClampOne(m_aCaret);
    ClampOne(m_aAnchor);
}

void CodeEditView::SetFoldingEnabled(bool bEnabled)
{
    if (m_bFoldingEnabled == bEnabled)
        return;
    m_bFoldingEnabled = bEnabled;
    if (bEnabled)
        RebuildFolds();
    else
    {
        m_aFolds.clear();
        m_aFoldedStarts.clear();
    }
    RebuildVisibleLines();
    ClampCaretToVisible();
    if (!m_aLines.empty())
    {
        const Position aCaret = ClampPosition(m_aCaret);
        m_nWantedColumn = VisualColumn(m_aLines[aCaret.Line], aCaret.Column);
    }
    if (GetDrawingArea())
        ConfigureScrollBars();
    Invalidate();
}

bool CodeEditView::HasFoldedRanges() const
{
    for (const FoldRange& rFold : m_aFolds)
        if (rFold.bFolded)
            return true;
    return false;
}

bool CodeEditView::CanFold() const
{
    if (!m_bFoldingEnabled)
        return false;
    for (const FoldRange& rFold : m_aFolds)
        if (!rFold.bFolded && rFold.nStart <= m_aCaret.Line && m_aCaret.Line <= rFold.nEnd)
            return true;
    return false;
}

bool CodeEditView::CanUnfold() const
{
    if (!m_bFoldingEnabled)
        return false;
    const FoldRange* pFold = FindFoldAtLine(m_aCaret.Line);
    return pFold && pFold->bFolded;
}

bool CodeEditView::FoldAtLine(sal_Int32 nLine)
{
    FoldRange* pFold = FindFoldAtLine(nLine);
    if (!pFold || pFold->bFolded)
        return false;
    CloseCompletion();
    CloseSignatureHelp();
    pFold->bFolded = true;
    auto it = std::lower_bound(m_aFoldedStarts.begin(), m_aFoldedStarts.end(), nLine);
    if (it == m_aFoldedStarts.end() || *it != nLine)
        m_aFoldedStarts.insert(it, nLine);

    const Position aCaretBefore = m_aCaret;
    const Position aAnchorBefore = m_aAnchor;
    RebuildVisibleLines();
    ClampCaretToVisible();
    const bool bMoved = m_aCaret.Line != aCaretBefore.Line
                        || m_aCaret.Column != aCaretBefore.Column
                        || m_aAnchor.Line != aAnchorBefore.Line
                        || m_aAnchor.Column != aAnchorBefore.Column;
    if (!m_aLines.empty())
    {
        const Position aCaret = ClampPosition(m_aCaret);
        m_nWantedColumn = VisualColumn(m_aLines[aCaret.Line], aCaret.Column);
    }
    if (GetDrawingArea())
        ConfigureScrollBars();
    if (bMoved)
        ScrollInto(m_aCaret, false);
    Invalidate();
    CaretMoved();
    return true;
}

bool CodeEditView::UnfoldAtLine(sal_Int32 nLine)
{
    FoldRange* pFold = FindFoldAtLine(nLine);
    if (!pFold || !pFold->bFolded)
        return false;
    CloseCompletion();
    CloseSignatureHelp();
    pFold->bFolded = false;
    m_aFoldedStarts.erase(std::remove(m_aFoldedStarts.begin(), m_aFoldedStarts.end(), nLine),
                          m_aFoldedStarts.end());
    RebuildVisibleLines();
    ClampCaretToVisible();
    if (!m_aLines.empty())
    {
        const Position aCaret = ClampPosition(m_aCaret);
        m_nWantedColumn = VisualColumn(m_aLines[aCaret.Line], aCaret.Column);
    }
    if (GetDrawingArea())
        ConfigureScrollBars();
    Invalidate();
    CaretMoved();
    return true;
}

bool CodeEditView::Fold()
{
    if (!m_bFoldingEnabled)
        return false;
    const FoldRange* pTarget = nullptr;
    for (const FoldRange& rFold : m_aFolds)
    {
        if (rFold.bFolded || m_aCaret.Line < rFold.nStart || m_aCaret.Line > rFold.nEnd)
            continue;
        if (!pTarget)
            pTarget = &rFold;
        else
        {
            const sal_Int32 nSpan = rFold.nEnd - rFold.nStart;
            const sal_Int32 nBestSpan = pTarget->nEnd - pTarget->nStart;
            if (nSpan < nBestSpan || (nSpan == nBestSpan && rFold.nStart > pTarget->nStart))
                pTarget = &rFold;
        }
    }
    return pTarget && FoldAtLine(pTarget->nStart);
}

bool CodeEditView::Unfold()
{
    if (!m_bFoldingEnabled)
        return false;
    const FoldRange* pFold = FindFoldAtLine(m_aCaret.Line);
    if (!pFold || !pFold->bFolded)
        return false;
    return UnfoldAtLine(m_aCaret.Line);
}

bool CodeEditView::FoldAll()
{
    if (!m_bFoldingEnabled || m_aFolds.empty())
        return false;
    bool bChanged = false;
    m_aFoldedStarts.clear();
    for (FoldRange& rFold : m_aFolds)
    {
        if (!rFold.bFolded)
            bChanged = true;
        rFold.bFolded = true;
        m_aFoldedStarts.push_back(rFold.nStart);
    }
    if (!bChanged)
        return false;
    CloseCompletion();
    CloseSignatureHelp();

    const Position aCaretBefore = m_aCaret;
    const Position aAnchorBefore = m_aAnchor;
    RebuildVisibleLines();
    ClampCaretToVisible();
    const bool bMoved = m_aCaret.Line != aCaretBefore.Line
                        || m_aCaret.Column != aCaretBefore.Column
                        || m_aAnchor.Line != aAnchorBefore.Line
                        || m_aAnchor.Column != aAnchorBefore.Column;
    if (!m_aLines.empty())
    {
        const Position aCaret = ClampPosition(m_aCaret);
        m_nWantedColumn = VisualColumn(m_aLines[aCaret.Line], aCaret.Column);
    }
    if (GetDrawingArea())
        ConfigureScrollBars();
    if (bMoved)
        ScrollInto(m_aCaret, false);
    Invalidate();
    CaretMoved();
    return true;
}

bool CodeEditView::UnfoldAll()
{
    if (!m_bFoldingEnabled || !HasFoldedRanges())
        return false;
    CloseCompletion();
    CloseSignatureHelp();
    m_aFoldedStarts.clear();
    for (FoldRange& rFold : m_aFolds)
        rFold.bFolded = false;
    RebuildVisibleLines();
    ClampCaretToVisible();
    if (!m_aLines.empty())
    {
        const Position aCaret = ClampPosition(m_aCaret);
        m_nWantedColumn = VisualColumn(m_aLines[aCaret.Line], aCaret.Column);
    }
    if (GetDrawingArea())
        ConfigureScrollBars();
    Invalidate();
    CaretMoved();
    return true;
}

bool CodeEditView::ToggleFoldAtLine(sal_Int32 nLine)
{
    const FoldRange* pFold = FindFoldAtLine(nLine);
    if (!pFold)
        return false;
    return pFold->bFolded ? UnfoldAtLine(nLine) : FoldAtLine(nLine);
}

bool CodeEditView::Before(const Position& rA, const Position& rB)
{
    return rA.Line < rB.Line || (rA.Line == rB.Line && rA.Column < rB.Column);
}

CodeEditView::Position CodeEditView::EndOf(const Position& rStart, const OUString& rText)
{
    Position aEnd = rStart;
    sal_Int32 nLast = 0;
    for (sal_Int32 n = rText.indexOf('\n'); n >= 0; n = rText.indexOf('\n', n + 1))
    {
        ++aEnd.Line;
        nLast = n + 1;
    }
    aEnd.Column = aEnd.Line == rStart.Line ? rStart.Column + rText.getLength()
                                           : rText.getLength() - nLast;
    return aEnd;
}

CodeEditView::Position CodeEditView::ClampPosition(Position aPosition) const
{
    aPosition.Line = std::clamp<sal_Int32>(aPosition.Line, 0, m_aLines.size() - 1);
    aPosition.Column = std::clamp<sal_Int32>(aPosition.Column, 0, m_aLines[aPosition.Line].getLength());
    return aPosition;
}

OUString CodeEditView::TextIn(const Range& rRange) const
{
    if (rRange.Start.Line == rRange.End.Line)
        return m_aLines[rRange.Start.Line].copy(rRange.Start.Column,
                                                rRange.End.Column - rRange.Start.Column);
    OUStringBuffer aText;
    aText.append(m_aLines[rRange.Start.Line].subView(rRange.Start.Column));
    for (sal_Int32 nLine = rRange.Start.Line + 1; nLine < rRange.End.Line; ++nLine)
        aText.append('\n').append(m_aLines[nLine]);
    aText.append('\n').append(m_aLines[rRange.End.Line].subView(0, rRange.End.Column));
    return aText.makeStringAndClear();
}

bool CodeEditView::HasSelection() const
{
    if (m_bRect)
        return m_nAnchorVisual != m_nCaretVisual;
    return m_aCaret.Line != m_aAnchor.Line || m_aCaret.Column != m_aAnchor.Column;
}

CodeEditView::Range CodeEditView::Selection() const
{
    Range aRange;
    if (Before(m_aCaret, m_aAnchor))
    {
        aRange.Start = m_aCaret;
        aRange.End = m_aAnchor;
    }
    else
    {
        aRange.Start = m_aAnchor;
        aRange.End = m_aCaret;
    }
    return aRange;
}

CodeEditView::Position CodeEditView::PreviousPosition(const Position& rPosition) const
{
    Position aResult = rPosition;
    if (aResult.Column > 0)
    {
        --aResult.Column;
        const OUString& rLine = m_aLines[aResult.Line];
        if (aResult.Column > 0 && rtl::isLowSurrogate(rLine[aResult.Column])
            && rtl::isHighSurrogate(rLine[aResult.Column - 1]))
            --aResult.Column;
    }
    else if (aResult.Line > 0)
    {
        --aResult.Line;
        aResult.Column = m_aLines[aResult.Line].getLength();
    }
    return aResult;
}

CodeEditView::Position CodeEditView::NextPosition(const Position& rPosition) const
{
    Position aResult = rPosition;
    const OUString& rLine = m_aLines[aResult.Line];
    if (aResult.Column < rLine.getLength())
    {
        if (rtl::isHighSurrogate(rLine[aResult.Column]) && aResult.Column + 1 < rLine.getLength()
            && rtl::isLowSurrogate(rLine[aResult.Column + 1]))
            ++aResult.Column;
        ++aResult.Column;
    }
    else if (static_cast<size_t>(aResult.Line) + 1 < m_aLines.size())
    {
        ++aResult.Line;
        aResult.Column = 0;
    }
    return aResult;
}

namespace
{
enum class CharClass
{
    Space,
    Word,
    Other
};
CharClass ClassOf(sal_Unicode c)
{
    if (c == ' ' || c == '\t')
        return CharClass::Space;
    if (c == '_' || rtl::isAsciiAlphanumeric(c) || c > 0x7F)
        return CharClass::Word;
    return CharClass::Other;
}

/// the characters that come before a place in the text, a line break counting
/// for one -- the measure every count a status bar shows is made in
sal_Int32 OffsetOf(const std::vector<OUString>& rLines, sal_Int32 nLine, sal_Int32 nColumn)
{
    sal_Int32 nOffset = nColumn;
    for (sal_Int32 n = 0; n < nLine; ++n)
        nOffset += rLines[n].getLength() + 1;
    return nOffset;
}

std::vector<sal_Int32> LineStartsOf(const std::vector<OUString>& rLines)
{
    std::vector<sal_Int32> aStarts;
    aStarts.reserve(rLines.size());
    sal_Int32 nOffset = 0;
    for (const OUString& rLine : rLines)
    {
        aStarts.push_back(nOffset);
        nOffset += rLine.getLength() + 1;
    }
    return aStarts;
}

css::code::core::Position PositionOfOffset(const std::vector<OUString>& rLines,
                                           const std::vector<sal_Int32>& rStarts, sal_Int32 nOffset)
{
    const auto it = std::upper_bound(rStarts.begin(), rStarts.end(), nOffset);
    sal_Int32 nLine = static_cast<sal_Int32>(it - rStarts.begin()) - 1;
    nLine = std::clamp<sal_Int32>(nLine, 0, static_cast<sal_Int32>(rLines.size()) - 1);
    const sal_Int32 nColumn
        = std::clamp<sal_Int32>(nOffset - rStarts[nLine], 0, rLines[nLine].getLength());
    return { nLine, nColumn };
}

icu::UnicodeString ToUnicode(const OUString& rText)
{
    return icu::UnicodeString(reinterpret_cast<const char16_t*>(rText.getStr()), rText.getLength());
}

OUString FromUnicode(const icu::UnicodeString& rText)
{
    return OUString(reinterpret_cast<const sal_Unicode*>(rText.getBuffer()), rText.length());
}

int HexValueOf(sal_Unicode c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

void AppendCodePoint(OUStringBuffer& rBuffer, sal_uInt32 nCode)
{
    if (nCode <= 0xFFFF)
        rBuffer.append(static_cast<sal_Unicode>(nCode));
    else if (nCode <= 0x10FFFF)
    {
        nCode -= 0x10000;
        rBuffer.append(static_cast<sal_Unicode>(0xD800 + (nCode >> 10)));
        rBuffer.append(static_cast<sal_Unicode>(0xDC00 + (nCode & 0x3FF)));
    }
}

/// The escapes the extended search mode understands: \n, \r, \t, \0,
/// \xHH, \x{...}, \uHHHH and the other C escapes; an unknown one is kept
/// as the two characters it was typed as.
OUString DecodeExtendedEscapes(const OUString& rText)
{
    OUStringBuffer aResult;
    const sal_Int32 nLength = rText.getLength();
    for (sal_Int32 i = 0; i < nLength; ++i)
    {
        const sal_Unicode c = rText[i];
        if (c != '\\' || i + 1 >= nLength)
        {
            aResult.append(c);
            continue;
        }
        const sal_Unicode e = rText[++i];
        switch (e)
        {
            case 'n':
                aResult.append('\n');
                break;
            case 'r':
                aResult.append('\r');
                break;
            case 't':
                aResult.append('\t');
                break;
            case '0':
                aResult.append(sal_Unicode(0));
                break;
            case 'a':
                aResult.append('\a');
                break;
            case 'b':
                aResult.append('\b');
                break;
            case 'f':
                aResult.append('\f');
                break;
            case 'v':
                aResult.append('\v');
                break;
            case '\\':
                aResult.append('\\');
                break;
            case 'x':
            case 'u':
            {
                const sal_Int32 nStart = i + 1;
                if (e == 'x' && nStart < nLength && rText[nStart] == '{')
                {
                    const sal_Int32 nClose = rText.indexOf('}', nStart + 1);
                    if (nClose > nStart + 1)
                    {
                        sal_uInt32 nValue = 0;
                        bool bValid = true;
                        for (sal_Int32 n = nStart + 1; n < nClose; ++n)
                        {
                            const int nDigit = HexValueOf(rText[n]);
                            if (nDigit < 0 || n - nStart > 6)
                            {
                                bValid = false;
                                break;
                            }
                            nValue = (nValue << 4) | sal_uInt32(nDigit);
                        }
                        if (bValid && nValue <= 0x10FFFF)
                        {
                            AppendCodePoint(aResult, nValue);
                            i = nClose;
                            break;
                        }
                    }
                }
                const sal_Int32 nMaxDigits = e == 'x' ? 2 : 4;
                sal_Int32 nCount = 0;
                while (nCount < nMaxDigits && nStart + nCount < nLength
                       && HexValueOf(rText[nStart + nCount]) >= 0)
                    ++nCount;
                if (e == 'u' && nCount != 4)
                    nCount = 0;
                if (nCount == 0)
                {
                    aResult.append('\\').append(e);
                    break;
                }
                sal_uInt32 nValue = 0;
                for (sal_Int32 n = 0; n < nCount; ++n)
                    nValue = (nValue << 4) | sal_uInt32(HexValueOf(rText[nStart + n]));
                AppendCodePoint(aResult, nValue);
                i += nCount;
                break;
            }
            default:
                aResult.append('\\').append(e);
                break;
        }
    }
    return aResult.makeStringAndClear();
}

/// A literal text made safe for the ICU matcher: punctuation is escaped, and
/// the characters an extended search can name (a line break, a tab, a NUL)
/// become their regex escapes rather than a backslash before a control byte.
OUString EscapeRegexLiteral(const OUString& rText)
{
    OUStringBuffer aEscaped;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
        {
            case '\n':
                aEscaped.append("\\n");
                break;
            case '\r':
                aEscaped.append("\\r");
                break;
            case '\t':
                aEscaped.append("\\t");
                break;
            case 0:
                aEscaped.append("\\x{0}");
                break;
            default:
                if (c < 128 && !rtl::isAsciiAlphanumeric(c) && c != ' ' && c != '_')
                    aEscaped.append('\\');
                aEscaped.append(c);
                break;
        }
    }
    return aEscaped.makeStringAndClear();
}

/// The text taken literally (after the extended escapes, when that is the
/// mode) unless it is a regular expression, with the whole word frame if
/// asked for -- the same shape codeservices::FindPattern gives the search in
/// files, so the two kinds of search agree about what a match is.
OUString FindPatternOf(const OUString& rFind, CodeEditView::SearchMode eMode, bool bWholeWord)
{
    OUString aPattern;
    if (eMode == CodeEditView::SearchMode::Regex)
        aPattern = rFind;
    else
    {
        const OUString aLiteral = eMode == CodeEditView::SearchMode::Extended
                                      ? DecodeExtendedEscapes(rFind)
                                      : rFind;
        aPattern = EscapeRegexLiteral(aLiteral);
    }
    if (bWholeWord)
        aPattern = u"\\b(?:"_ustr + aPattern + u")\\b"_ustr;
    return aPattern;
}

std::unique_ptr<icu::RegexMatcher> MakeMatcher(const OUString& rFind,
                                               const CodeEditView::FindOptions& rOptions,
                                               UErrorCode& rError)
{
    const OUString aPattern = FindPatternOf(rFind, rOptions.eMode, rOptions.bWholeWord);
    uint32_t nFlags = UREGEX_MULTILINE;
    if (!rOptions.bMatchCase)
        nFlags |= UREGEX_CASE_INSENSITIVE;
    return std::make_unique<icu::RegexMatcher>(ToUnicode(aPattern), nFlags, rError);
}

struct MatchOffsets
{
    sal_Int32 nStart;
    sal_Int32 nEnd;
};

std::vector<MatchOffsets> CollectMatches(icu::RegexMatcher& rMatcher,
                                         const icu::UnicodeString& rInput, UErrorCode& rError)
{
    std::vector<MatchOffsets> aMatches;
    rMatcher.reset(rInput);
    rError = U_ZERO_ERROR;
    while (rMatcher.find(rError) && U_SUCCESS(rError))
    {
        const sal_Int32 nStart = rMatcher.start(rError);
        const sal_Int32 nEnd = rMatcher.end(rError);
        if (U_FAILURE(rError))
            break;
        if (!aMatches.empty() && nStart == aMatches.back().nStart && nEnd == aMatches.back().nEnd)
            break;
        aMatches.push_back({ nStart, nEnd });
        if (nStart == nEnd && nStart >= rInput.length())
            break;
    }
    return aMatches;
}
}

CodeEditView::Position CodeEditView::WordLeft(Position aPosition) const
{
    // over the blanks, then over the run of one kind before them; a line
    // break counts as a step of its own
    if (aPosition.Column == 0)
        return PreviousPosition(aPosition);
    const OUString& rLine = m_aLines[aPosition.Line];
    sal_Int32 nColumn = aPosition.Column;
    while (nColumn > 0 && ClassOf(rLine[nColumn - 1]) == CharClass::Space)
        --nColumn;
    if (nColumn > 0)
    {
        const CharClass eClass = ClassOf(rLine[nColumn - 1]);
        while (nColumn > 0 && ClassOf(rLine[nColumn - 1]) == eClass)
            --nColumn;
    }
    aPosition.Column = nColumn;
    return aPosition;
}

CodeEditView::Position CodeEditView::WordRight(Position aPosition) const
{
    const OUString& rLine = m_aLines[aPosition.Line];
    if (aPosition.Column >= rLine.getLength())
        return NextPosition(aPosition);
    sal_Int32 nColumn = aPosition.Column;
    const CharClass eClass = ClassOf(rLine[nColumn]);
    if (eClass != CharClass::Space)
        while (nColumn < rLine.getLength() && ClassOf(rLine[nColumn]) == eClass)
            ++nColumn;
    while (nColumn < rLine.getLength() && ClassOf(rLine[nColumn]) == CharClass::Space)
        ++nColumn;
    aPosition.Column = nColumn;
    return aPosition;
}

void CodeEditView::SelectWordAt(const Position& rPosition)
{
    const OUString& rLine = m_aLines[rPosition.Line];
    sal_Int32 nStart = rPosition.Column;
    sal_Int32 nEnd = rPosition.Column;
    if (!rLine.isEmpty())
    {
        const sal_Int32 nAt = std::min<sal_Int32>(rPosition.Column, rLine.getLength() - 1);
        const CharClass eClass = ClassOf(rLine[nAt]);
        nStart = nAt;
        nEnd = nAt + 1;
        while (nStart > 0 && ClassOf(rLine[nStart - 1]) == eClass)
            --nStart;
        while (nEnd < rLine.getLength() && ClassOf(rLine[nEnd]) == eClass)
            ++nEnd;
    }
    m_aAnchor = { rPosition.Line, nStart };
    m_aCaret = { rPosition.Line, nEnd };
    m_nWantedColumn = VisualColumn(rLine, nEnd);
}

// ---- geometry and scrolling -----------------------------------------------

tools::Long CodeEditView::GutterWidth() const
{
    if (!LineNumbers)
        return FoldMarginWidth() + MarginWidth();
    sal_Int32 nDigits = 3;
    for (size_t n = m_aLines.size(); n >= 1000; n /= 10)
        ++nDigits;
    return FoldMarginWidth() + MarginWidth() + nDigits * m_nCharWidth + 2 * Padding;
}

tools::Long CodeEditView::ColumnX(const OUString& rLine, sal_Int32 nColumn) const
{
    return GutterWidth() + Padding + VisualColumn(rLine, nColumn) * m_nCharWidth
           - m_xScroll->hadjustment_get_value();
}

CodeEditView::Position CodeEditView::PositionAt(const Point& rPoint) const
{
    if (!m_bFontMeasured || m_aVisibleLines.empty())
        return {};
    const tools::Long nY = rPoint.Y() + m_xScroll->vadjustment_get_value();
    const sal_Int32 nRow = std::clamp<sal_Int32>(
        nY < 0 ? 0 : nY / m_nLineHeight, 0, RowCount() - 1);
    Position aPosition;
    aPosition.Line = m_aVisibleLines[nRow];
    const tools::Long nX = rPoint.X() - GutterWidth() - Padding + m_xScroll->hadjustment_get_value();
    const sal_Int32 nVisual
        = static_cast<sal_Int32>(std::max<tools::Long>(0, (nX + m_nCharWidth / 2) / m_nCharWidth));
    aPosition.Column = ColumnOfVisual(m_aLines[aPosition.Line], nVisual);
    return aPosition;
}

void CodeEditView::ConfigureScrollBars()
{
    if (!m_bFontMeasured || m_bConfiguring)
        return; // the first Paint measures, and configures
    // Configuring the bars may resize the drawing area (a bar appears or
    // vanishes and takes some of the viewport with it), which comes back here;
    // so go on until the size no longer changes.
    m_bConfiguring = true;
    for (int nTry = 0; nTry < 4; ++nTry)
    {
        const Size aSize = GetOutputSizePixel();
        const tools::Long nGutter = GutterWidth();
        // the gutter does not scroll, so it is part of the extent
        const tools::Long nHeight = static_cast<tools::Long>(RowCount()) * m_nLineHeight;
        const tools::Long nWidth
            = nGutter + Padding + (m_nMaxColumns + (m_bFoldingEnabled ? 4 : 1)) * m_nCharWidth;
        m_xScroll->vadjustment_configure(
            std::min<tools::Long>(m_xScroll->vadjustment_get_value(),
                                  std::max<tools::Long>(0, nHeight - aSize.Height())),
            nHeight, m_nLineHeight, aSize.Height() * 9 / 10, aSize.Height());
        m_xScroll->hadjustment_configure(
            std::min<tools::Long>(m_xScroll->hadjustment_get_value(),
                                  std::max<tools::Long>(0, nWidth - aSize.Width())),
            nWidth, m_nCharWidth * 4, aSize.Width() * 9 / 10, aSize.Width());
        if (GetOutputSizePixel() == aSize)
            break;
    }
    m_bConfiguring = false;
    SyncHScroll();
}

void CodeEditView::SyncHScroll()
{
    if (!m_xHScroll || m_bSyncingScroll)
        return;
    m_bSyncingScroll = true;
    // upper and page first: the value is held between them
    m_xHScroll->adjustment_set_upper(m_xScroll->hadjustment_get_upper());
    m_xHScroll->adjustment_set_page_size(m_xScroll->hadjustment_get_page_size());
    m_xHScroll->adjustment_set_step_increment(std::max<tools::Long>(1, m_nCharWidth * 4));
    m_xHScroll->adjustment_set_page_increment(
        std::max<tools::Long>(1, m_xScroll->hadjustment_get_page_size() * 9 / 10));
    m_xHScroll->adjustment_set_value(m_xScroll->hadjustment_get_value());
    m_bSyncingScroll = false;
    // the bar is there when the text is wider than the window, not always;
    // showing it only takes height, so the width does not change by it
    const bool bNeeded = m_xScroll->hadjustment_get_upper() > m_xScroll->hadjustment_get_page_size();
    if (bNeeded != m_xHScroll->get_visible())
        m_xHScroll->set_visible(bNeeded);
}

IMPL_LINK_NOARG(CodeEditView, HScrollHdl, weld::Scrollbar&, void)
{
    if (m_bSyncingScroll)
        return;
    m_bSyncingScroll = true;
    m_xScroll->hadjustment_set_value(m_xHScroll->adjustment_get_value());
    m_bSyncingScroll = false;
    Invalidate();
    if (m_aViewChangedHdl)
        m_aViewChangedHdl();
}

void CodeEditView::Resize()
{
    ConfigureScrollBars();
    Invalidate();
}

void CodeEditView::StyleUpdated()
{
    m_bFontMeasured = false;
    if (GetDrawingArea())
        GetDrawingArea()->get_ref_device().SetBackground(
            Application::GetSettings().GetStyleSettings().GetFieldColor());
    Invalidate();
}

IMPL_LINK_NOARG(CodeEditView, ScrollHdl, weld::ScrolledWindow&, void)
{
    SyncHScroll();
    Invalidate();
    if (m_aViewChangedHdl)
        m_aViewChangedHdl();
}

void CodeEditView::ScrollInto(const Position& rPosition, bool bCentre)
{
    if (!m_bFontMeasured || GetOutputSizePixel().Height() <= 0)
    {
        m_bRevealPending = true; // the first Paint knows the sizes
        return;
    }
    const Size aSize = GetOutputSizePixel();
    Position aPosition = ClampPosition(rPosition);
    if (m_bFoldingEnabled && IsLineHidden(aPosition.Line))
        MakeLineVisible(aPosition.Line);

    const sal_Int32 nRow = std::max<sal_Int32>(0, RowOfLine(aPosition.Line));
    const tools::Long nTop = nRow * m_nLineHeight;
    const tools::Long nValue = m_xScroll->vadjustment_get_value();
    if (nTop < nValue)
        m_xScroll->vadjustment_set_value(
            std::max<tools::Long>(0, bCentre ? nTop - aSize.Height() / 3 : nTop));
    else if (nTop + m_nLineHeight > nValue + aSize.Height())
        m_xScroll->vadjustment_set_value(bCentre ? nTop - aSize.Height() / 3
                                                 : nTop + m_nLineHeight - aSize.Height());

    // the text area is what is right of the numbers
    const tools::Long nTextWidth = aSize.Width() - GutterWidth() - Padding;
    const tools::Long nLeft = VisualColumn(m_aLines[aPosition.Line], aPosition.Column) * m_nCharWidth;
    const tools::Long nHValue = m_xScroll->hadjustment_get_value();
    if (nLeft < nHValue)
        m_xScroll->hadjustment_set_value(std::max<tools::Long>(0, nLeft - nTextWidth / 4));
    else if (nLeft + m_nCharWidth > nHValue + nTextWidth)
        m_xScroll->hadjustment_set_value(nLeft + m_nCharWidth * 2 - nTextWidth);
    SyncHScroll();
    Invalidate();
}

void CodeEditView::RevealPosition(const Position& rPosition)
{
    MoveCaret(rPosition, false);
    ScrollInto(m_aCaret, true);
}

void CodeEditView::RevealRange(const css::code::core::Range& rRange, bool bTakeFocus)
{
    MoveCaret(rRange.Start, false);
    MoveCaret(rRange.End, true);
    ScrollInto(m_aCaret, true);
    if (bTakeFocus)
        GrabFocus();
}

void CodeEditView::ReplaceRange(const css::code::core::Range& rRange, const OUString& rNewText)
{
    MoveCaret(rRange.Start, false);
    MoveCaret(rRange.End, true);
    InsertText(rNewText, false);
    ScrollInto(m_aCaret, true);
}

// ---- the caret ------------------------------------------------------------

void CodeEditView::CaretMoved()
{
    UpdateSignatureHelp();
    ResetBlink();
    NotifyStatus();
    if (m_aViewChangedHdl)
        m_aViewChangedHdl();
}

void CodeEditView::NotifyStatus()
{
    if (!m_aStatusHdl)
        return;
    const Status aStatus = GetStatus();
    if (m_bStatusKnown && aStatus == m_aLastStatus)
        return;
    m_aLastStatus = aStatus;
    m_bStatusKnown = true;
    m_aStatusHdl();
}

CodeEditView::Status CodeEditView::GetStatus() const
{
    Status aStatus;
    aStatus.eLineEnding = m_eLineEnding;
    aStatus.eIndent = m_eIndent;
    if (m_aLines.empty())
        return aStatus;
    const Position aCaret = ClampPosition(m_aCaret);
    const OUString& rLine = m_aLines[aCaret.Line];
    aStatus.nLine = aCaret.Line + 1;
    aStatus.nCharacter = aCaret.Column + 1;
    aStatus.nColumn = VisualColumn(rLine, aCaret.Column) + 1;
    aStatus.bIndented = rLine.startsWith(" ") || rLine.startsWith("\t");
    return aStatus;
}

sal_Int32 CodeEditView::CaretOffset() const
{
    if (m_aLines.empty())
        return 0;
    const Position aCaret = ClampPosition(m_aCaret);
    return OffsetOf(m_aLines, aCaret.Line, aCaret.Column);
}

sal_Int32 CodeEditView::SelectedChars() const
{
    if (!HasSelection() || m_aLines.empty())
        return 0;

    if (m_bRect)
    {
        // Of every row it covers a rectangle holds what stands between its two
        // visual columns -- and a visual column is not a column of characters
        // wherever a tab reaches on past the next stop.
        const Position aFirst = ClampPosition(m_aAnchor.Line <= m_aCaret.Line ? m_aAnchor
                                                                              : m_aCaret);
        const Position aLast = ClampPosition(m_aAnchor.Line <= m_aCaret.Line ? m_aCaret
                                                                             : m_aAnchor);
        const sal_Int32 nLeft = std::min(m_nAnchorVisual, m_nCaretVisual);
        const sal_Int32 nRight = std::max(m_nAnchorVisual, m_nCaretVisual);
        sal_Int32 nChars = 0;
        for (sal_Int32 n = aFirst.Line; n <= aLast.Line; ++n)
            nChars += ColumnOfVisual(m_aLines[n], nRight) - ColumnOfVisual(m_aLines[n], nLeft);
        return nChars;
    }

    const Range aRange = Selection();
    return OffsetOf(m_aLines, aRange.End.Line, aRange.End.Column)
           - OffsetOf(m_aLines, aRange.Start.Line, aRange.Start.Column);
}

sal_Int32 CodeEditView::SelectedLines() const
{
    if (!HasSelection() || m_aLines.empty())
        return 0;
    const Range aRange = Selection();
    return aRange.End.Line - aRange.Start.Line + 1;
}

CodeEditView::ViewState CodeEditView::GetViewState() const
{
    ViewState aState;
    aState.aCaret = ClampPosition(m_aCaret);
    if (m_bFontMeasured && m_nLineHeight > 0 && m_nCharWidth > 0)
    {
        const sal_Int32 nRow = std::clamp<sal_Int32>(
            static_cast<sal_Int32>(m_xScroll->vadjustment_get_value() / m_nLineHeight), 0,
            std::max<sal_Int32>(0, RowCount() - 1));
        aState.nTopLine = RowCount() > 0 ? m_aVisibleLines[nRow] : 0;
        aState.nLeftColumn
            = static_cast<sal_Int32>(m_xScroll->hadjustment_get_value() / m_nCharWidth);
    }
    else if (m_nZoomTopLine >= 0)
    {
        // not drawn yet: what is waiting for the first drawing
        aState.nTopLine = m_nZoomTopLine;
        aState.nLeftColumn = m_nZoomLeftColumn;
    }
    return aState;
}

void CodeEditView::SetViewState(const ViewState& rState)
{
    m_bRect = false;
    m_aCaret = ClampPosition(rState.aCaret);
    if (m_bFoldingEnabled && IsLineHidden(m_aCaret.Line))
        MakeLineVisible(m_aCaret.Line);
    m_aAnchor = m_aCaret;
    m_nWantedColumn = VisualColumn(m_aLines[m_aCaret.Line], m_aCaret.Column);
    const sal_Int32 nTop = std::clamp<sal_Int32>(rState.nTopLine, 0, m_aLines.size() - 1);
    sal_Int32 nTopRow = RowOfLine(nTop);
    if (nTopRow < 0)
    {
        auto it = std::lower_bound(m_aVisibleLines.begin(), m_aVisibleLines.end(), nTop);
        nTopRow = it != m_aVisibleLines.end() ? static_cast<sal_Int32>(it - m_aVisibleLines.begin())
                                              : std::max<sal_Int32>(0, RowCount() - 1);
    }
    if (m_bFontMeasured && m_nLineHeight > 0 && m_nCharWidth > 0)
    {
        m_xScroll->vadjustment_set_value(nTopRow * m_nLineHeight);
        m_xScroll->hadjustment_set_value(std::max<sal_Int32>(0, rState.nLeftColumn) * m_nCharWidth);
        SyncHScroll();
    }
    else
    {
        // the first drawing measures the font, and puts the window there
        m_nZoomTopLine = nTop;
        m_nZoomLeftColumn = std::max<sal_Int32>(0, rState.nLeftColumn);
    }
    NotifyStatus();
    Invalidate();
}

void CodeEditView::SetZoom(int nPercent)
{
    nPercent = std::clamp(nPercent, MinZoom, MaxZoom);
    if (nPercent == m_nZoom)
        return;
    if (m_bFontMeasured && m_nLineHeight > 0 && m_nCharWidth > 0)
    {
        const sal_Int32 nRow = std::clamp<sal_Int32>(
            static_cast<sal_Int32>(m_xScroll->vadjustment_get_value() / m_nLineHeight), 0,
            std::max<sal_Int32>(0, RowCount() - 1));
        m_nZoomTopLine = RowCount() > 0 ? m_aVisibleLines[nRow] : 0;
        m_nZoomLeftColumn = static_cast<sal_Int32>(m_xScroll->hadjustment_get_value() / m_nCharWidth);
    }
    m_nZoom = nPercent;
    m_bFontMeasured = false;
    Invalidate();
}

bool CodeEditView::Command(const CommandEvent& rEvent)
{
    if (rEvent.GetCommand() != CommandEventId::Wheel)
        return false;
    const CommandWheelData* pWheel = rEvent.GetWheelData();
    if (!pWheel || pWheel->GetMode() != CommandWheelMode::ZOOM)
        return false;
    // a notch is 10%; a touch pad's small steps still count for one
    const tools::Long nNotches = pWheel->GetNotchDelta() ? pWheel->GetNotchDelta()
                                                         : (pWheel->GetDelta() > 0 ? 1 : -1);
    const int nBefore = m_nZoom;
    SetZoom(m_nZoom + static_cast<int>(nNotches) * 10);
    if (m_nZoom != nBefore && m_aZoomHdl)
        m_aZoomHdl(m_nZoom);
    return true;
}

void CodeEditView::ConvertLineEndings(LineEnding eTo)
{
    if (eTo == LineEnding::Mixed)
        return;
    OUString aText = m_xDocument->getText();
    aText = aText.replaceAll("\r\n", "\n").replaceAll("\r", "\n");
    if (eTo == LineEnding::CRLF)
        aText = aText.replaceAll("\n", "\r\n");
    else if (eTo == LineEnding::CR)
        aText = aText.replaceAll("\n", "\r");
    if (aText == m_xDocument->getText())
        return;
    try
    {
        m_xDocument->setText(aText);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot convert the line endings: " << rException.Message);
        return;
    }
    Refresh();
}

void CodeEditView::ConvertIndentation(bool bToSpaces)
{
    const OUString aText = m_xDocument->getText();
    OUStringBuffer aResult;
    for (sal_Int32 nStart = 0; nStart <= aText.getLength();)
    {
        // a line with its terminator, which stays as it is
        sal_Int32 nEnd = aText.indexOf('\n', nStart);
        nEnd = nEnd < 0 ? aText.getLength() : nEnd + 1;
        sal_Int32 nBlank = nStart, nWidth = 0;
        for (; nBlank < nEnd && (aText[nBlank] == ' ' || aText[nBlank] == '\t'); ++nBlank)
            nWidth += aText[nBlank] == '\t' ? TabWidth - nWidth % TabWidth : 1;
        if (bToSpaces)
            for (sal_Int32 n = 0; n < nWidth; ++n)
                aResult.append(' ');
        else
        {
            for (sal_Int32 n = 0; n < nWidth / TabWidth; ++n)
                aResult.append('\t');
            for (sal_Int32 n = 0; n < nWidth % TabWidth; ++n)
                aResult.append(' ');
        }
        aResult.append(aText.subView(nBlank, nEnd - nBlank));
        if (nEnd >= aText.getLength())
            break;
        nStart = nEnd;
    }
    const OUString aNew = aResult.makeStringAndClear();
    if (aNew == aText)
        return;
    try
    {
        m_xDocument->setText(aNew);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot convert the indentation: " << rException.Message);
        return;
    }
    Refresh();
}

void CodeEditView::ResetBlink()
{
    m_bCaretOn = true;
    if (!CaretBlink)
        m_aBlink.Stop();
    else if (m_bFocused)
        m_aBlink.Start();
}

IMPL_LINK_NOARG(CodeEditView, BlinkHdl, Timer*, void)
{
    m_bCaretOn = !m_bCaretOn;
    if (!m_bFontMeasured || !GetDrawingArea())
        return;
    // only the caret's own line, or the lines of the rectangle
    const sal_Int32 nFrom = m_bRect ? RectFirstLine() : m_aCaret.Line;
    const sal_Int32 nTo = m_bRect ? RectLastLine() : m_aCaret.Line;
    auto itFrom = std::lower_bound(m_aVisibleLines.begin(), m_aVisibleLines.end(), nFrom);
    auto itTo = std::upper_bound(m_aVisibleLines.begin(), m_aVisibleLines.end(), nTo);
    if (itFrom == itTo)
        return;
    const sal_Int32 nFirstRow = static_cast<sal_Int32>(itFrom - m_aVisibleLines.begin());
    const sal_Int32 nLastRow = static_cast<sal_Int32>(itTo - m_aVisibleLines.begin()) - 1;
    const tools::Long nY = nFirstRow * m_nLineHeight - m_xScroll->vadjustment_get_value();
    Invalidate(tools::Rectangle(
        Point(0, nY), Size(GetOutputSizePixel().Width(), (nLastRow - nFirstRow + 1) * m_nLineHeight)));
}

void CodeEditView::GetFocus()
{
    m_bFocused = true;
    CaretMoved();
    Invalidate();
}

void CodeEditView::LoseFocus()
{
    CloseCompletion();
    m_bFocused = false;
    m_aBlink.Stop();
    m_bCaretOn = true;
    Invalidate();
}

void CodeEditView::MoveCaret(Position aPosition, bool bExtend, bool bKeepWantedColumn)
{
    Position aTarget = ClampPosition(aPosition);
    if (m_bFoldingEnabled && IsLineHidden(aTarget.Line))
    {
        MakeLineVisible(aTarget.Line);
        aTarget = ClampPosition(aTarget);
    }
    m_bRect = false;
    m_aCaret = aTarget;
    if (!bExtend)
        m_aAnchor = m_aCaret;
    if (!bKeepWantedColumn)
        m_nWantedColumn = VisualColumn(m_aLines[m_aCaret.Line], m_aCaret.Column);
    ScrollInto(m_aCaret, false);
    CaretMoved();
    Invalidate();
}

// ---- editing --------------------------------------------------------------

// What was at a range moves tokens that lay after it, and drops those that
// overlap it: after an edit the old colours of what is left of the line are
// right, the new text is plain, and the analysis soon says the rest.
void CodeEditView::ShiftTokens(const Range& rRange, const OUString& rNewText)
{
    const Position aEndNew = EndOf(rRange.Start, rNewText);
    const sal_Int32 nLineDelta = aEndNew.Line - rRange.End.Line;
    std::vector<std::vector<SemanticToken>> aNew(
        std::max<sal_Int32>(1, static_cast<sal_Int32>(m_aTokens.size()) + nLineDelta));
    for (size_t nLine = 0; nLine < m_aTokens.size(); ++nLine)
        for (const SemanticToken& rToken : m_aTokens[nLine])
        {
            const sal_Int32 nColumn = rToken.Start.Column;
            const bool bBefore = static_cast<sal_Int32>(nLine) < rRange.Start.Line
                                 || (static_cast<sal_Int32>(nLine) == rRange.Start.Line
                                     && nColumn + rToken.Length <= rRange.Start.Column);
            const bool bAfter = static_cast<sal_Int32>(nLine) > rRange.End.Line
                                || (static_cast<sal_Int32>(nLine) == rRange.End.Line
                                    && nColumn >= rRange.End.Column);
            SemanticToken aToken = rToken;
            if (bBefore)
            {
            }
            else if (bAfter)
            {
                aToken.Start.Line += nLineDelta;
                if (static_cast<sal_Int32>(nLine) == rRange.End.Line)
                    aToken.Start.Column += aEndNew.Column - rRange.End.Column;
            }
            else
                continue;
            if (aToken.Start.Line >= 0 && static_cast<size_t>(aToken.Start.Line) < aNew.size())
                aNew[aToken.Start.Line].push_back(aToken);
        }
    m_aTokens = std::move(aNew);
}

void CodeEditView::Replace(const Range& rRange, const OUString& rNewText, bool bRecord, bool bMerge)
{
    // The one place every change of the text passes through -- typing, pasting,
    // deleting, the line commands, drag and drop -- which is why observing mode is
    // refused here rather than in each of its callers.  What is on the disk is
    // already safe; what is being protected is the text in this window.
    if (m_bObserveMode)
        return;

    const Position aCaretBefore = m_aCaret;
    const OUString aOld = TextIn(rRange);
    if (aOld.isEmpty() && rNewText.isEmpty())
        return;

    css::code::document::TextEdit aEdit;
    aEdit.Range = rRange;
    aEdit.NewText = rNewText;
    try
    {
        m_xDocument->applyEdit(aEdit);
        m_nOwnVersion = m_xDocument->getVersion();
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot edit the document: " << rException.Message);
        return;
    }
    ShiftTokens(rRange, rNewText);
    ShiftDiagnostics(rRange, rNewText);
    ShiftFoldedStarts(rRange, rNewText);
    const Position aEndNew = EndOf(rRange.Start, rNewText);

    if (bRecord)
    {
        m_aRedo.clear();
        bool bMerged = false;
        if (bMerge && !m_bChain && !m_aUndo.empty() && aOld.isEmpty() && rNewText.getLength() == 1)
        {
            UndoStep& rLast = m_aUndo.back();
            const Position aLastEnd = EndOf(rLast.aStart, rLast.aNew);
            if (rLast.aOld.isEmpty() && !rLast.aNew.isEmpty() && aLastEnd.Line == rRange.Start.Line
                && aLastEnd.Column == rRange.Start.Column
                && rLast.aCaretAfter.Line == aCaretBefore.Line
                && rLast.aCaretAfter.Column == aCaretBefore.Column
                && rLast.aNew.indexOf('\n') < 0
                // a word is one step, the blanks and punctuation after it another
                && (ClassOf(rLast.aNew[rLast.aNew.getLength() - 1]) == ClassOf(rNewText[0])))
            {
                rLast.aNew += rNewText;
                rLast.aCaretAfter = aEndNew;
                bMerged = true;
            }
        }
        if (!bMerged)
        {
            m_aUndo.push_back({ rRange.Start, aOld, rNewText, aCaretBefore, aEndNew, m_bChain });
            if (m_aUndo.size() > 1000)
                m_aUndo.erase(m_aUndo.begin());
        }
    }

    m_aCaret = aEndNew;
    m_aAnchor = aEndNew;
    Refresh();
    m_nWantedColumn = VisualColumn(m_aLines[m_aCaret.Line], m_aCaret.Column);
    ScrollInto(m_aCaret, false);
    CaretMoved();
}

void CodeEditView::Undo()
{
    CloseCompletion();
    // Undo is refused where Replace is, but not by it: the stack would have lost
    // the step and gained a redo, having changed nothing.
    if (m_bObserveMode)
        return;
    // a chain of steps is one action: back to the one that began it
    while (!m_aUndo.empty())
    {
        const UndoStep aStep = m_aUndo.back();
        m_aUndo.pop_back();
        Range aCurrent;
        aCurrent.Start = aStep.aStart;
        aCurrent.End = EndOf(aStep.aStart, aStep.aNew);
        Replace(aCurrent, aStep.aOld, false);
        // Replace() ends with the caret after the restored text, and keeps the
        // outcome of Refresh() for the undo stack: ours, not "somebody else's"
        MoveCaret(aStep.aCaretBefore, false);
        m_aRedo.push_back(aStep);
        if (!aStep.bChained)
            break;
    }
}

void CodeEditView::Redo()
{
    CloseCompletion();
    if (m_bObserveMode)
        return;
    bool bFirst = true;
    while (!m_aRedo.empty() && (bFirst || m_aRedo.back().bChained))
    {
        bFirst = false;
        const UndoStep aStep = m_aRedo.back();
        m_aRedo.pop_back();
        Range aCurrent;
        aCurrent.Start = aStep.aStart;
        aCurrent.End = EndOf(aStep.aStart, aStep.aOld);
        Replace(aCurrent, aStep.aNew, false);
        MoveCaret(aStep.aCaretAfter, false);
        m_aUndo.push_back(aStep);
    }
}

// ---- the rectangular selection ----------------------------------------------

tools::Long CodeEditView::VisualX(sal_Int32 nVisual) const
{
    return GutterWidth() + Padding + nVisual * m_nCharWidth - m_xScroll->hadjustment_get_value();
}

sal_Int32 CodeEditView::VisualAt(const Point& rPoint) const
{
    if (!m_bFontMeasured)
        return 0;
    const tools::Long nX = rPoint.X() - GutterWidth() - Padding + m_xScroll->hadjustment_get_value();
    return static_cast<sal_Int32>(std::max<tools::Long>(0, (nX + m_nCharWidth / 2) / m_nCharWidth));
}

sal_Int32 CodeEditView::RectFirstLine() const { return std::min(m_aAnchor.Line, m_aCaret.Line); }
sal_Int32 CodeEditView::RectLastLine() const { return std::max(m_aAnchor.Line, m_aCaret.Line); }
sal_Int32 CodeEditView::RectLeft() const { return std::min(m_nAnchorVisual, m_nCaretVisual); }
sal_Int32 CodeEditView::RectRight() const { return std::max(m_nAnchorVisual, m_nCaretVisual); }

void CodeEditView::BeginRect()
{
    if (m_bRect)
        return;
    m_nAnchorVisual = VisualColumn(m_aLines[m_aAnchor.Line], m_aAnchor.Column);
    m_nCaretVisual = VisualColumn(m_aLines[m_aCaret.Line], m_aCaret.Column);
    m_bRect = true;
}

void CodeEditView::MoveRect(sal_Int32 nLine, sal_Int32 nVisual)
{
    nLine = std::clamp<sal_Int32>(nLine, 0, m_aLines.size() - 1);
    m_nCaretVisual = std::max<sal_Int32>(0, nVisual);
    m_aCaret = { nLine, ColumnOfVisual(m_aLines[nLine], m_nCaretVisual) };
    m_nWantedColumn = m_nCaretVisual;
    ScrollInto({ nLine, m_aCaret.Column }, false);
    CaretMoved();
    Invalidate();
}

void CodeEditView::CollapseRect()
{
    if (!m_bRect)
        return;
    m_bRect = false;
    m_aAnchor = m_aCaret;
}

OUString CodeEditView::RectText() const
{
    OUStringBuffer aText;
    for (sal_Int32 nLine = RectFirstLine(); nLine <= RectLastLine(); ++nLine)
    {
        if (nLine != RectFirstLine())
            aText.append('\n');
        const OUString& rLine = m_aLines[nLine];
        const sal_Int32 nFrom = ColumnOfVisual(rLine, RectLeft());
        const sal_Int32 nTo = ColumnOfVisual(rLine, RectRight());
        aText.append(rLine.subView(nFrom, std::max<sal_Int32>(0, nTo - nFrom)));
    }
    return aText.makeStringAndClear();
}

void CodeEditView::RectReplace(sal_Int32 nVLow, sal_Int32 nVHigh,
                               const std::vector<OUString>& rTexts, sal_Int32 nNewVisual)
{
    const sal_Int32 nFirst = RectFirstLine();
    const sal_Int32 nLast = RectLastLine();
    const sal_Int32 nAnchorLine = m_aAnchor.Line;
    const sal_Int32 nCaretLine = m_aCaret.Line;
    const Position aCaretBefore = m_aCaret;
    m_bChain = false;
    // from the bottom up: an edit leaves the lines above it where they are
    for (sal_Int32 nLine = nLast; nLine >= nFirst; --nLine)
    {
        const OUString& rLine = m_aLines[nLine];
        OUString aText = rTexts.size() == 1 ? rTexts[0] : rTexts[nLine - nFirst];
        const sal_Int32 nStart = ColumnOfVisual(rLine, nVLow);
        const sal_Int32 nEnd = nVHigh > nVLow ? ColumnOfVisual(rLine, nVHigh) : nStart;
        // a line too short to reach the rectangle is padded out to it
        const sal_Int32 nLength = VisualColumn(rLine, rLine.getLength());
        if (!aText.isEmpty() && nLength < nVLow)
        {
            OUStringBuffer aPad;
            for (sal_Int32 n = nLength; n < nVLow; ++n)
                aPad.append(' ');
            aText = aPad.makeStringAndClear() + aText;
        }
        if (nStart == nEnd && aText.isEmpty())
            continue;
        m_aCaret = aCaretBefore;
        Replace(Range{ { nLine, nStart }, { nLine, nEnd } }, aText, true);
        m_bChain = true; // the rest of the lines undo together with the first edit
    }
    m_bChain = false;
    m_bRect = true;
    m_nAnchorVisual = m_nCaretVisual = std::max<sal_Int32>(0, nNewVisual);
    m_aAnchor = { nAnchorLine, ColumnOfVisual(m_aLines[nAnchorLine], m_nCaretVisual) };
    m_aCaret = { nCaretLine, ColumnOfVisual(m_aLines[nCaretLine], m_nCaretVisual) };
    m_nWantedColumn = m_nCaretVisual;
    ScrollInto(m_aCaret, false);
    CaretMoved();
    Invalidate();
}

void CodeEditView::InsertText(const OUString& rText, bool bTyping)
{
    // one kind of line break inside: what the document's own lines are split at
    OUString aText = rText.replaceAll("\r\n", "\n").replaceAll("\r", "\n");
    if (m_bRect)
    {
        std::vector<OUString> aTexts;
        for (sal_Int32 nStart = 0;;)
        {
            const sal_Int32 nEol = aText.indexOf('\n', nStart);
            aTexts.push_back(aText.copy(nStart, nEol < 0 ? aText.getLength() - nStart : nEol - nStart));
            if (nEol < 0)
                break;
            nStart = nEol + 1;
        }
        const size_t nLines = RectLastLine() - RectFirstLine() + 1;
        if (aTexts.size() == 1 || aTexts.size() == nLines)
        {
            sal_Int32 nWidth = 0;
            for (const OUString& rPart : aTexts)
                nWidth = std::max(nWidth, VisualColumn(rPart, rPart.getLength()));
            // one text for every line, or one per line (a rectangle pasted into one)
            RectReplace(RectLeft(), RectRight(), aTexts, RectLeft() + nWidth);
            return;
        }
        // text that fits no rectangle goes where the caret is
        CollapseRect();
    }
    if (aText.isEmpty() && !HasSelection())
        return;
    const bool bSelection = HasSelection();
    Range aRange = bSelection ? Selection() : Range{ m_aCaret, m_aCaret };
    Replace(aRange, aText, true, bTyping && !bSelection);
}

void CodeEditView::InsertNewLine()
{
    if (m_bRect)
    {
        if (HasSelection())
            RectReplace(RectLeft(), RectRight(), { OUString() }, RectLeft());
        CollapseRect();
    }
    const OUString& rLine = m_aLines[Selection().Start.Line];
    const sal_Int32 nColumn = Selection().Start.Column;
    sal_Int32 nIndent = 0;
    while (AutoIndent && nIndent < rLine.getLength() && nIndent < nColumn
           && (rLine[nIndent] == ' ' || rLine[nIndent] == '\t'))
        ++nIndent;
    OUString aText = u"\n"_ustr + rLine.copy(0, nIndent);
    // after an opening brace the next line goes one level in -- one level of the
    // unit the file is indented with, which is what IndentLines puts in and not
    // four spaces of somebody else's setting
    sal_Int32 nBefore = nColumn;
    while (nBefore > 0 && (rLine[nBefore - 1] == ' ' || rLine[nBefore - 1] == '\t'))
        --nBefore;
    if (AutoIndent && IndentAfterBrace && nBefore > 0 && rLine[nBefore - 1] == '{')
        aText += InsertSpaces ? u"                "_ustr.copy(0, TabWidth) : u"\t"_ustr;
    InsertText(aText, false);
}

void CodeEditView::DeleteBackward(bool bWord)
{
    if (m_bRect)
    {
        if (HasSelection())
            RectReplace(RectLeft(), RectRight(), { OUString() }, RectLeft());
        else if (RectLeft() > 0)
            RectReplace(RectLeft() - 1, RectLeft(), { OUString() }, RectLeft() - 1);
        return;
    }
    if (HasSelection())
    {
        Replace(Selection(), OUString(), true);
        return;
    }
    if (m_aCaret.Line == 0 && m_aCaret.Column == 0)
        return;
    Range aRange;
    aRange.Start = bWord ? WordLeft(m_aCaret) : PreviousPosition(m_aCaret);
    aRange.End = m_aCaret;
    Replace(aRange, OUString(), true);
}

void CodeEditView::DeleteForward(bool bWord)
{
    if (m_bRect)
    {
        if (HasSelection())
            RectReplace(RectLeft(), RectRight(), { OUString() }, RectLeft());
        else
            RectReplace(RectLeft(), RectLeft() + 1, { OUString() }, RectLeft());
        return;
    }
    if (HasSelection())
    {
        Replace(Selection(), OUString(), true);
        return;
    }
    Range aRange;
    aRange.Start = m_aCaret;
    aRange.End = bWord ? WordRight(m_aCaret) : NextPosition(m_aCaret);
    if (!Before(aRange.Start, aRange.End))
        return;
    Replace(aRange, OUString(), true);
}

void CodeEditView::Copy()
{
    if (!HasSelection() || !GetDrawingArea())
        return;
    try
    {
        vcl::unohelper::TextDataObject::CopyStringTo(m_bRect ? RectText() : TextIn(Selection()),
                                                     GetDrawingArea()->get_clipboard());
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot copy: " << rException.Message);
    }
}

void CodeEditView::Cut()
{
    if (!HasSelection())
        return;
    // Not the Copy half alone: a Cut that copied and then could not delete would
    // leave the user believing the text had moved.  Copy is what observing mode
    // is for.
    if (m_bObserveMode)
        return;
    Copy();
    if (m_bRect)
        RectReplace(RectLeft(), RectRight(), { OUString() }, RectLeft());
    else
        Replace(Selection(), OUString(), true);
}

void CodeEditView::Paste()
{
    if (!GetDrawingArea())
        return;
    try
    {
        uno::Reference<datatransfer::clipboard::XClipboard> xClipboard
            = GetDrawingArea()->get_clipboard();
        if (!xClipboard.is())
            return;
        uno::Reference<datatransfer::XTransferable> xContents = xClipboard->getContents();
        if (!xContents.is())
            return;
        datatransfer::DataFlavor aFlavor;
        aFlavor.MimeType = u"text/plain;charset=utf-16"_ustr;
        aFlavor.HumanPresentableName = u"Unicode text"_ustr;
        aFlavor.DataType = cppu::UnoType<OUString>::get();
        if (!xContents->isDataFlavorSupported(aFlavor))
            return;
        OUString aText;
        xContents->getTransferData(aFlavor) >>= aText;
        InsertText(aText, false);
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("code", "cannot paste: " << rException.Message);
    }
}

// ---- input ----------------------------------------------------------------

bool CodeEditView::HandleKey(const KeyEvent& rEvent)
{
    const vcl::KeyCode& rCode = rEvent.GetKeyCode();
    const sal_uInt16 nKey = rCode.GetCode();
    const bool bShift = rCode.IsShift();
    const bool bCtrl = rCode.IsMod1();
    // Alt+Shift+arrows grow a rectangular selection; any other Alt is the menu's
    if (rCode.IsMod2() && !bShift && !bCtrl && (nKey == KEY_UP || nKey == KEY_DOWN))
    {
        CloseCompletion();
        MoveLines(nKey == KEY_UP);
        return true;
    }
    if (rCode.IsMod2())
    {
        if (!bShift || (nKey != KEY_LEFT && nKey != KEY_RIGHT && nKey != KEY_UP && nKey != KEY_DOWN))
            return false;
        BeginRect();
        const sal_Int32 nLine = m_aCaret.Line;
        if (nKey == KEY_LEFT)
            MoveRect(nLine, std::max<sal_Int32>(0, m_nCaretVisual - 1));
        else if (nKey == KEY_RIGHT)
            MoveRect(nLine, m_nCaretVisual + 1);
        else
            MoveRect(nLine + (nKey == KEY_UP ? -1 : 1), m_nCaretVisual);
        return true;
    }
    // moving the caret ends a rectangular selection, where the caret is
    if (m_bRect)
        switch (nKey)
        {
            case KEY_LEFT:
            case KEY_RIGHT:
            case KEY_UP:
            case KEY_DOWN:
            case KEY_PAGEUP:
            case KEY_PAGEDOWN:
            case KEY_HOME:
            case KEY_END:
                CollapseRect();
                break;
            default:
                break;
        }

    // the proposals take a few keys first
    if (m_bCompActive && !bCtrl && !rCode.IsMod2())
    {
        switch (nKey)
        {
            case KEY_UP:
                MoveCompletionSelection(-1);
                return true;
            case KEY_DOWN:
                MoveCompletionSelection(1);
                return true;
            case KEY_PAGEUP:
                MoveCompletionSelection(-9);
                return true;
            case KEY_PAGEDOWN:
                MoveCompletionSelection(9);
                return true;
            case KEY_RETURN:
            case KEY_TAB:
                if (!bShift)
                {
                    AcceptCompletion();
                    return true;
                }
                CloseCompletion();
                break;
            case KEY_ESCAPE:
                CloseCompletion();
                return true;
            case KEY_LEFT:
            case KEY_RIGHT:
            case KEY_HOME:
            case KEY_END:
                CloseCompletion();
                break;
            default:
                break;
        }
    }
    else if (nKey == KEY_ESCAPE && !bCtrl && m_bCompPending)
        CloseCompletion();
    if (nKey == KEY_ESCAPE && !bCtrl && m_bSigActive)
    {
        CloseSignatureHelp();
        return true;
    }
    // Ctrl+Shift+Space asks for the parameters of the call by hand
    if (bCtrl && bShift && !rCode.IsMod2() && nKey == KEY_SPACE)
    {
        RequestSignatureHelp();
        return true;
    }
    if (nKey == KEY_F9 && !bCtrl && !bShift && !rCode.IsMod2() && m_bBreakpointArea)
    {
        ToggleBreakpointAt(m_aCaret.Line);
        return true;
    }
    if (bCtrl && !rCode.IsMod2())
    {
        switch (nKey)
        {
            case KEY_DIVIDE:
                if (!bShift)
                {
                    ToggleComment();
                    return true;
                }
                break;
            case KEY_D:
                if (!bShift)
                {
                    DuplicateLines();
                    return true;
                }
                break;
            case KEY_L:
                if (bShift)
                {
                    DeleteLines();
                    return true;
                }
                break;
            case KEY_G:
                if (!bShift)
                {
                    GoToLine();
                    return true;
                }
                break;
            default:
                break;
        }
    }
    // Ctrl+Space asks for proposals by hand
    if (bCtrl && !bShift && !rCode.IsMod2() && nKey == KEY_SPACE)
    {
        if (!m_bRect)
        {
            CloseCompletion();
            RequestCompletion(WordStart(m_aCaret), false);
        }
        return true;
    }

    const sal_Int32 nPage
        = std::max<sal_Int32>(1, GetOutputSizePixel().Height() / std::max<tools::Long>(1, m_nLineHeight) - 1);
    const Range aSelection = Selection();

    switch (nKey)
    {
        case KEY_LEFT:
            if (HasSelection() && !bShift && !bCtrl)
                MoveCaret(aSelection.Start, false);
            else
                MoveCaret(bCtrl ? WordLeft(m_aCaret) : PreviousPosition(m_aCaret), bShift);
            return true;
        case KEY_RIGHT:
            if (HasSelection() && !bShift && !bCtrl)
                MoveCaret(aSelection.End, false);
            else
                MoveCaret(bCtrl ? WordRight(m_aCaret) : NextPosition(m_aCaret), bShift);
            return true;
        case KEY_UP:
        case KEY_DOWN:
        case KEY_PAGEUP:
        case KEY_PAGEDOWN:
        {
            const sal_Int32 nStep = nKey == KEY_UP ? -1 : nKey == KEY_DOWN ? 1
                                    : nKey == KEY_PAGEUP ? -nPage : nPage;
            const sal_Int32 nRows = std::max<sal_Int32>(1, RowCount());
            const sal_Int32 nRow = std::clamp<sal_Int32>(RowOfLine(m_aCaret.Line), 0, nRows - 1);
            const sal_Int32 nTargetRow = std::clamp<sal_Int32>(nRow + nStep, 0, nRows - 1);
            const sal_Int32 nLine = m_aVisibleLines[nTargetRow];
            Position aPosition{ nLine, ColumnOfVisual(m_aLines[nLine], m_nWantedColumn) };
            // up on the first line goes to its start, down on the last to its end
            if (nTargetRow == nRow && nStep < 0)
                aPosition.Column = 0;
            else if (nTargetRow == nRow && nStep > 0)
                aPosition.Column = m_aLines[nLine].getLength();
            const bool bEdge = nTargetRow == nRow;
            MoveCaret(aPosition, bShift, !bEdge);
            return true;
        }
        case KEY_HOME:
        {
            if (bCtrl)
            {
                MoveCaret({ 0, 0 }, bShift);
                return true;
            }
            const OUString& rLine = m_aLines[m_aCaret.Line];
            sal_Int32 nFirst = 0;
            while (nFirst < rLine.getLength() && (rLine[nFirst] == ' ' || rLine[nFirst] == '\t'))
                ++nFirst;
            // first the first word, again for the very start of the line
            MoveCaret({ m_aCaret.Line, m_aCaret.Column == nFirst ? 0 : nFirst }, bShift);
            return true;
        }
        case KEY_END:
            if (bCtrl)
                MoveCaret({ static_cast<sal_Int32>(m_aLines.size()) - 1,
                            m_aLines.back().getLength() },
                          bShift);
            else
                MoveCaret({ m_aCaret.Line, m_aLines[m_aCaret.Line].getLength() }, bShift);
            return true;
        case KEY_RETURN:
            InsertNewLine();
            return true;
        case KEY_BACKSPACE:
            DeleteBackward(bCtrl);
            UpdateCompletionFilter();
            return true;
        case KEY_DELETE:
            if (bShift && !bCtrl)
                Cut();
            else
                DeleteForward(bCtrl);
            return true;
        case KEY_TAB:
        {
            if (bCtrl)
                return false;
            // several lines selected: all of them go in or out
            if (!m_bRect && HasSelection() && Selection().Start.Line != Selection().End.Line)
            {
                IndentLines(bShift);
                return true;
            }
            if (bShift)
            {
                // one level out of the caret's line
                const sal_Int32 nLine = m_aCaret.Line;
                const OUString& rLine = m_aLines[nLine];
                sal_Int32 nCut = 0;
                if (!rLine.isEmpty() && rLine[0] == '\t')
                    nCut = 1;
                else
                    while (nCut < TabWidth && nCut < rLine.getLength() && rLine[nCut] == ' ')
                        ++nCut;
                if (nCut > 0)
                    Replace(Range{ { nLine, 0 }, { nLine, nCut } }, OUString(), true);
                return true;
            }
            // to the next tab stop
            const sal_Int32 nVisual
                = m_bRect ? RectLeft()
                          : VisualColumn(m_aLines[Selection().Start.Line], Selection().Start.Column);
            if (InsertSpaces)
                InsertText(OUString::Concat(std::u16string_view(u"                ")
                                                .substr(0, TabWidth - nVisual % TabWidth)),
                           false);
            else
                InsertText(u"\t"_ustr, false);
            return true;
        }
        default:
            break;
    }

    // Shortcuts are not the editor's to decide: a Ctrl combination, a function
    // key, Shift+Insert mean what the accelerator configuration says (and so
    // what the active key scheme says), and the command they name comes back
    // to the editor as a slot (Copy, Undo, ...).  A key the configuration does
    // not bind does nothing, and is never text.  gtk would offer the keys to
    // the accelerators anyway, Qt does not, so they are asked here, the same
    // on both.
    if (!rCode.IsMod2()
        && (bCtrl || (nKey >= KEY_F1 && nKey <= KEY_F26) || (bShift && nKey == KEY_INSERT)))
    {
        if (SfxViewShell* pShell = SfxViewShell::Current())
            if (pShell->KeyInput(rEvent))
                return true;
        return false;
    }

    const sal_Unicode cChar = rEvent.GetCharCode();
    if (cChar >= 32 && cChar != 127)
    {
        if (TryAutoClose(cChar))
        {
            if (cChar == '(')
                RequestSignatureHelp();
            return true;
        }
        InsertText(OUString(cChar), true);
        CompletionAfterTyping(cChar);
        return true;
    }
    return false;
}

void CodeEditView::SelectAll()
{
    m_bRect = false;
    m_aAnchor = { 0, 0 };
    const Position aEnd{ static_cast<sal_Int32>(m_aLines.size()) - 1, m_aLines.back().getLength() };
    // A hidden last line stays hidden: selecting all text is also how one copies
    // it, and opening the last fold for that would throw away the view the user
    // arranged just before asking.
    if (m_bFoldingEnabled && IsLineHidden(aEnd.Line))
    {
        m_aCaret = aEnd;
        m_nWantedColumn = VisualColumn(m_aLines[aEnd.Line], aEnd.Column);
        CaretMoved();
        Invalidate();
        return;
    }
    MoveCaret(aEnd, true);
}

OUString CodeEditView::GetSelectedText() const
{
    if (!HasSelection())
        return OUString();
    return m_bRect ? RectText() : TextIn(Selection());
}

CodeEditView::FindResult CodeEditView::FindNext(const OUString& rFind,
                                                const FindOptions& rOptions,
                                                bool bBackward) const
{
    FindResult aResult;
    if (rFind.isEmpty())
    {
        aResult.eStatus = SearchStatus::Empty;
        return aResult;
    }
    const OUString aText = GetText();
    const icu::UnicodeString aInput = ToUnicode(aText);
    UErrorCode eError = U_ZERO_ERROR;
    std::unique_ptr<icu::RegexMatcher> xMatcher = MakeMatcher(rFind, rOptions, eError);
    if (U_FAILURE(eError))
    {
        aResult.eStatus = SearchStatus::InvalidPattern;
        return aResult;
    }

    sal_Int32 nStartOffset = 0;
    if (HasSelection() && !m_bRect)
    {
        const Range aSelection = Selection();
        const Position aAt = bBackward ? aSelection.Start : aSelection.End;
        nStartOffset = OffsetOf(m_aLines, aAt.Line, aAt.Column);
    }
    else
    {
        const Position aCaret = ClampPosition(m_aCaret);
        nStartOffset = OffsetOf(m_aLines, aCaret.Line, aCaret.Column);
    }

    const std::vector<MatchOffsets> aMatches = CollectMatches(*xMatcher, aInput, eError);
    if (aMatches.empty())
    {
        aResult.eStatus = SearchStatus::NotFound;
        return aResult;
    }

    const MatchOffsets* pChosen = nullptr;
    if (!bBackward)
    {
        for (const MatchOffsets& rMatch : aMatches)
            if (rMatch.nStart >= nStartOffset)
            {
                pChosen = &rMatch;
                break;
            }
        if (!pChosen && rOptions.bWrapAround)
            pChosen = &aMatches.front();
    }
    else
    {
        for (const MatchOffsets& rMatch : aMatches)
            if (rMatch.nStart < nStartOffset)
                pChosen = &rMatch;
        if (!pChosen && rOptions.bWrapAround)
            pChosen = &aMatches.back();
    }
    if (!pChosen)
    {
        aResult.eStatus = SearchStatus::NotFound;
        return aResult;
    }

    const std::vector<sal_Int32> aStarts = LineStartsOf(m_aLines);
    aResult.eStatus = SearchStatus::Found;
    aResult.aRange.Start = PositionOfOffset(m_aLines, aStarts, pChosen->nStart);
    aResult.aRange.End = PositionOfOffset(m_aLines, aStarts, pChosen->nEnd);
    return aResult;
}

CodeEditView::ReplaceResult CodeEditView::ReplaceSelection(const OUString& rFind,
                                                           const OUString& rReplacement,
                                                           const FindOptions& rOptions)
{
    ReplaceResult aResult;
    if (m_bObserveMode)
    {
        aResult.eStatus = SearchStatus::ReadOnly;
        return aResult;
    }
    if (rFind.isEmpty())
    {
        aResult.eStatus = SearchStatus::Empty;
        return aResult;
    }
    if (!HasSelection() || m_bRect)
    {
        aResult.eStatus = SearchStatus::NotFound;
        return aResult;
    }

    const OUString aText = GetText();
    const icu::UnicodeString aInput = ToUnicode(aText);
    UErrorCode eError = U_ZERO_ERROR;
    std::unique_ptr<icu::RegexMatcher> xMatcher = MakeMatcher(rFind, rOptions, eError);
    if (U_FAILURE(eError))
    {
        aResult.eStatus = SearchStatus::InvalidPattern;
        return aResult;
    }
    const Range aSelection = Selection();
    const sal_Int32 nSelStart = OffsetOf(m_aLines, aSelection.Start.Line, aSelection.Start.Column);
    const sal_Int32 nSelEnd = OffsetOf(m_aLines, aSelection.End.Line, aSelection.End.Column);
    xMatcher->reset(aInput);
    if (!xMatcher->find(nSelStart, eError) || U_FAILURE(eError)
        || xMatcher->start(eError) != nSelStart || xMatcher->end(eError) != nSelEnd)
    {
        aResult.eStatus = SearchStatus::NotFound;
        return aResult;
    }

    OUString aNewText = rReplacement;
    if (rOptions.eMode == SearchMode::Regex)
    {
        icu::UnicodeString aReplaced;
        xMatcher->appendReplacement(aReplaced, ToUnicode(rReplacement), eError);
        if (U_FAILURE(eError))
        {
            aResult.eStatus = SearchStatus::InvalidReplacement;
            return aResult;
        }
        icu::UnicodeString aPart;
        aReplaced.extractBetween(nSelStart, aReplaced.length(), aPart);
        aNewText = FromUnicode(aPart);
    }
    else if (rOptions.eMode == SearchMode::Extended)
        aNewText = DecodeExtendedEscapes(rReplacement);

    Replace(aSelection, aNewText, true);
    aResult.eStatus = SearchStatus::Found;
    aResult.nReplaced = 1;
    return aResult;
}

CodeEditView::ReplaceResult CodeEditView::ReplaceAll(const OUString& rFind,
                                                     const OUString& rReplacement,
                                                     const FindOptions& rOptions)
{
    ReplaceResult aResult;
    if (m_bObserveMode)
    {
        aResult.eStatus = SearchStatus::ReadOnly;
        return aResult;
    }
    if (rFind.isEmpty())
    {
        aResult.eStatus = SearchStatus::Empty;
        return aResult;
    }

    const OUString aText = GetText();
    const icu::UnicodeString aInput = ToUnicode(aText);
    UErrorCode eError = U_ZERO_ERROR;
    std::unique_ptr<icu::RegexMatcher> xMatcher = MakeMatcher(rFind, rOptions, eError);
    if (U_FAILURE(eError))
    {
        aResult.eStatus = SearchStatus::InvalidPattern;
        return aResult;
    }
    const std::vector<MatchOffsets> aMatches = CollectMatches(*xMatcher, aInput, eError);
    if (aMatches.empty())
    {
        aResult.eStatus = SearchStatus::NotFound;
        return aResult;
    }

    OUString aReplacementText = rReplacement;
    if (rOptions.eMode != SearchMode::Regex)
    {
        if (rOptions.eMode == SearchMode::Extended)
            aReplacementText = DecodeExtendedEscapes(rReplacement);
        OUStringBuffer aEscaped;
        for (sal_Int32 i = 0; i < aReplacementText.getLength(); ++i)
        {
            const sal_Unicode c = aReplacementText[i];
            if (c == '$' || c == '\\')
                aEscaped.append('\\');
            aEscaped.append(c);
        }
        aReplacementText = aEscaped.makeStringAndClear();
    }
    xMatcher->reset(aInput);
    eError = U_ZERO_ERROR;
    const icu::UnicodeString aReplaced
        = xMatcher->replaceAll(ToUnicode(aReplacementText), eError);
    if (U_FAILURE(eError))
    {
        aResult.eStatus = SearchStatus::InvalidReplacement;
        return aResult;
    }
    aResult.eStatus = SearchStatus::Found;
    aResult.nReplaced = static_cast<sal_Int32>(aMatches.size());
    const OUString aNewText = FromUnicode(aReplaced);
    if (aNewText == aText)
        return aResult;

    const Position aCaretBefore = ClampPosition(m_aCaret);
    const Position aAnchorBefore = ClampPosition(m_aAnchor);
    Range aAll;
    aAll.Start = { 0, 0 };
    aAll.End = { static_cast<sal_Int32>(m_aLines.size()) - 1,
                 m_aLines.back().getLength() };
    m_bRect = false;
    Replace(aAll, aNewText, true);
    // Replace leaves the caret at the end of what it wrote; put the caret and
    // the view back where the user was, clamped to the document that came back.
    m_aCaret = ClampPosition(aCaretBefore);
    m_aAnchor = ClampPosition(aAnchorBefore);
    m_nWantedColumn = VisualColumn(m_aLines[m_aCaret.Line], m_aCaret.Column);
    ScrollInto(m_aCaret, false);
    CaretMoved();
    Invalidate();
    return aResult;
}

bool CodeEditView::KeyInput(const KeyEvent& rEvent) { return HandleKey(rEvent); }

bool CodeEditView::MouseButtonDown(const MouseEvent& rEvent)
{
    if (!rEvent.IsLeft() && !rEvent.IsMiddle())
        return false;
    GrabFocus();
    if (m_bCompActive && rEvent.IsLeft())
    {
        const tools::Rectangle aRect = CompletionRect();
        if (aRect.Contains(rEvent.GetPosPixel()))
        {
            const size_t nRow = (rEvent.GetPosPixel().Y() - aRect.Top() - 1) / m_nLineHeight;
            if (m_nCompTop + nRow < m_aCompShown.size())
            {
                m_nCompSelected = m_nCompTop + nRow;
                if (rEvent.GetClicks() >= 2)
                    AcceptCompletion();
                else
                    Invalidate();
            }
            return true;
        }
        CloseCompletion();
    }
    if (rEvent.IsLeft() && m_bFoldingEnabled)
    {
        const sal_Int32 nEllipsisLine = FoldLineAtEllipsis(rEvent.GetPosPixel());
        if (nEllipsisLine >= 0)
        {
            UnfoldAtLine(nEllipsisLine);
            return true;
        }
    }
    // The fold strip is the rightmost part of the gutter, just before the text:
    // a click there toggles the block whose arrow is on that row.
    if (rEvent.IsLeft() && m_bFontMeasured && m_bFoldingEnabled)
    {
        const tools::Long nFoldX = GutterWidth() - FoldMarginWidth();
        if (rEvent.GetPosPixel().X() >= nFoldX && rEvent.GetPosPixel().X() < GutterWidth())
        {
            if (!m_aVisibleLines.empty() && m_nLineHeight > 0)
            {
                const tools::Long nY = rEvent.GetPosPixel().Y() + m_xScroll->vadjustment_get_value();
                const sal_Int32 nRow = std::clamp<sal_Int32>(
                    nY < 0 ? 0 : nY / m_nLineHeight, 0, RowCount() - 1);
                ToggleFoldAtLine(m_aVisibleLines[nRow]);
            }
            return true;
        }
    }
    // The margin, not the text: a click in its strip at the left of the gutter
    // asks for a breakpoint on that line.  Said twice, on purpose -- MarginWidth()
    // is zero without the area, but the click is the thing that must not happen,
    // not the width.
    if (rEvent.IsLeft() && m_bFontMeasured && m_bBreakpointArea
        && rEvent.GetPosPixel().X() < MarginWidth())
    {
        ToggleBreakpointAt(PositionAt(rEvent.GetPosPixel()).Line);
        return true;
    }
    const Position aPosition = PositionAt(rEvent.GetPosPixel());
    // Alt+click, or the middle button: drag out a rectangle
    if (rEvent.IsMiddle() || rEvent.IsMod2())
    {
        m_aAnchor = m_aCaret = aPosition;
        m_bRect = true;
        m_nAnchorVisual = m_nCaretVisual = VisualAt(rEvent.GetPosPixel());
        m_nWantedColumn = m_nCaretVisual;
        m_bDragging = true;
        CaretMoved();
        Invalidate();
        return true;
    }
    if (rEvent.GetClicks() == 2)
        SelectWordAt(aPosition);
    else if (rEvent.GetClicks() >= 3)
    {
        m_aAnchor = { aPosition.Line, 0 };
        m_aCaret = static_cast<size_t>(aPosition.Line) + 1 < m_aLines.size()
                           && !IsLineHidden(aPosition.Line + 1)
                       ? Position{ aPosition.Line + 1, 0 }
                       : Position{ aPosition.Line, m_aLines[aPosition.Line].getLength() };
    }
    else
    {
        MoveCaret(aPosition, rEvent.IsShift());
        m_bDragging = true;
        return true;
    }
    CaretMoved();
    Invalidate();
    return true;
}

bool CodeEditView::MouseMove(const MouseEvent& rEvent)
{
    if (m_bDragging)
    {
        if (m_bRect)
            MoveRect(PositionAt(rEvent.GetPosPixel()).Line, VisualAt(rEvent.GetPosPixel()));
        else
            MoveCaret(PositionAt(rEvent.GetPosPixel()), true);
        return true;
    }
    const bool bLeave = rEvent.IsLeaveWindow();
    const Point aMouse = bLeave ? Point(-1, -1) : rEvent.GetPosPixel();
    UpdateFoldHover(aMouse);
    const bool bArrow = !bLeave && m_bFontMeasured
                        && ((aMouse.X() >= 0 && aMouse.X() < GutterWidth())
                            || FoldLineAtEllipsis(aMouse) >= 0);
    if (bArrow != m_bArrowCursor && GetDrawingArea())
    {
        m_bArrowCursor = bArrow;
        GetDrawingArea()->set_cursor(bArrow ? PointerStyle::Arrow : PointerStyle::Text);
    }
    return false;
}

tools::Rectangle CodeEditView::FoldEllipsisRect(sal_Int32 nLine) const
{
    if (!m_bFontMeasured || m_nLineHeight <= 0 || m_nCharWidth <= 0 || nLine < 0
        || static_cast<size_t>(nLine) >= m_aLines.size())
        return {};
    const FoldRange* pFold = FindFoldAtLine(nLine);
    if (!pFold || !pFold->bFolded)
        return {};
    const sal_Int32 nRow = RowOfLine(nLine);
    if (nRow < 0)
        return {};
    const tools::Long nTop = m_xScroll->vadjustment_get_value();
    const OUString& rLine = m_aLines[nLine];
    const tools::Long nBoxX = ColumnX(rLine, rLine.getLength()) + m_nCharWidth;
    const tools::Long nBoxWidth = 3 * m_nCharWidth + 4;
    return tools::Rectangle(Point(nBoxX, nRow * m_nLineHeight - nTop),
                            Size(nBoxWidth, m_nLineHeight));
}

sal_Int32 CodeEditView::FoldLineAtEllipsis(const Point& rMouse) const
{
    if (!m_bFoldingEnabled || !m_bFontMeasured || m_nLineHeight <= 0 || m_aVisibleLines.empty())
        return -1;
    const tools::Long nY = rMouse.Y() + m_xScroll->vadjustment_get_value();
    if (nY < 0)
        return -1;
    const sal_Int32 nRow = nY / m_nLineHeight;
    if (nRow < 0 || nRow >= RowCount())
        return -1;
    const sal_Int32 nLine = m_aVisibleLines[nRow];
    const tools::Rectangle aRect = FoldEllipsisRect(nLine);
    return !aRect.IsEmpty() && aRect.Contains(rMouse) ? nLine : -1;
}

void CodeEditView::UpdateFoldHover(const Point& rMouse)
{
    sal_Int32 nHover = -1;
    if (m_bFoldingEnabled && m_bFontMeasured && m_nLineHeight > 0 && RowCount() > 0
        && FoldMarginWidth() > 0 && rMouse.X() >= 0 && rMouse.Y() >= 0)
    {
        const tools::Long nFoldWidth = FoldMarginWidth();
        const tools::Long nFoldX = GutterWidth() - nFoldWidth;
        const double nCenterX = nFoldX + nFoldWidth / 2.0;
        const tools::Long nTop = m_xScroll->vadjustment_get_value();
        const sal_Int32 nY = rMouse.Y() + nTop;
        if (nY >= 0 && nY / m_nLineHeight < RowCount())
        {
            const sal_Int32 nRow = nY / m_nLineHeight;
            const double nArm = FoldArm();
            const double nGap = FoldGuideGap();
            const double nTick = FoldTickLength();
            const double nRowCenter = nRow * m_nLineHeight - nTop + m_nLineHeight / 2.0;
            const FoldRange* pAtRow = FindFoldAtLine(m_aVisibleLines[nRow]);
            if (pAtRow)
            {
                const double nHalfY = pAtRow->bFolded ? nArm : nArm * 0.5;
                if (std::abs(rMouse.X() - nCenterX) <= nArm + 2.0
                    && std::abs(rMouse.Y() - nRowCenter) <= nHalfY + 2.0)
                    nHover = pAtRow->nStart;
            }
            if (nHover < 0)
            {
                const FoldRange* pBest = nullptr;
                for (const FoldRange& rFold : m_aFolds)
                {
                    if (rFold.bFolded)
                        continue;
                    const sal_Int32 nStartRow = RowOfLine(rFold.nStart);
                    const sal_Int32 nEndRow = RowOfLine(rFold.nEnd);
                    if (nStartRow < 0 || nEndRow < 0 || nRow < nStartRow || nRow > nEndRow)
                        continue;
                    const double nStartY = nStartRow * m_nLineHeight - nTop + m_nLineHeight / 2.0
                                           + nArm * 0.5 + nGap;
                    const double nEndY = nEndRow * m_nLineHeight - nTop + m_nLineHeight / 2.0;
                    const bool bOnLine = std::abs(rMouse.X() - nCenterX) <= 3.0
                                         && rMouse.Y() >= nStartY - 2.0
                                         && rMouse.Y() <= nEndY + 2.0;
                    const bool bOnTick = nRow == nEndRow && std::abs(rMouse.Y() - nEndY) <= 3.0
                                         && rMouse.X() >= nCenterX - 2.0
                                         && rMouse.X() <= nCenterX + nTick + 2.0;
                    if ((bOnLine || bOnTick)
                        && (!pBest || rFold.nStart > pBest->nStart))
                        pBest = &rFold;
                }
                if (pBest)
                    nHover = pBest->nStart;
            }
        }
    }
    if (nHover != m_nHoverFoldStart)
    {
        m_nHoverFoldStart = nHover;
        Invalidate();
    }
}

bool CodeEditView::MouseButtonUp(const MouseEvent&)
{
    const bool bWasDragging = m_bDragging;
    m_bDragging = false;
    return bWasDragging;
}

// ---- line commands --------------------------------------------------------

// The lines a command works on: those the selection touches, not counting the
// last when the selection ends at its very start.
void CodeEditView::LineSpan(sal_Int32& rFirst, sal_Int32& rLast) const
{
    if (m_bRect)
    {
        rFirst = RectFirstLine();
        rLast = RectLastLine();
        return;
    }
    const Range aRange = Selection();
    rFirst = aRange.Start.Line;
    rLast = aRange.End.Line;
    if (rLast > rFirst && aRange.End.Column == 0)
        --rLast;
}

// Puts new lines in place of the lines nFirst..nLast, as one undo step, and
// selects them.
void CodeEditView::ReplaceLines(sal_Int32 nFirst, sal_Int32 nLast,
                                const std::vector<OUString>& rLines)
{
    OUStringBuffer aText;
    for (size_t i = 0; i < rLines.size(); ++i)
    {
        if (i)
            aText.append('\n');
        aText.append(rLines[i]);
    }
    m_bRect = false;
    Replace(Range{ { nFirst, 0 }, { nLast, m_aLines[nLast].getLength() } },
            aText.makeStringAndClear(), true);
    m_aAnchor = { nFirst, 0 };
    Invalidate();
}

void CodeEditView::ToggleComment()
{
    sal_Int32 nFirst, nLast;
    LineSpan(nFirst, nLast);
    // The comment mark of the language the file is in.  A host with a language
    // table says what it is (SetLineCommentMarks); where it says nothing, the file
    // name is all there is to go by.
    std::vector<OUString> aMarks = CommentMarksForDocument();
    // The mark a line carries at nBlank, or none.  A language with more than one
    // (INI answers to ";" and "#") takes off what the line was actually commented
    // with, not the first mark of the list.
    auto MarkAt = [&aMarks](const OUString& rLine, sal_Int32 nBlank) -> const OUString*
    {
        for (const OUString& rMark : aMarks)
            if (rLine.match(rMark, nBlank))
                return &rMark;
        return nullptr;
    };
    const OUString& aMark = aMarks.front();

    // all commented already: take the marks off; else put them in, at the
    // shallowest indent so that the block stays aligned
    bool bAll = true;
    sal_Int32 nIndent = SAL_MAX_INT32;
    for (sal_Int32 i = nFirst; i <= nLast; ++i)
    {
        const OUString& rLine = m_aLines[i];
        sal_Int32 nBlank = 0;
        while (nBlank < rLine.getLength() && (rLine[nBlank] == ' ' || rLine[nBlank] == '\t'))
            ++nBlank;
        if (nBlank == rLine.getLength())
            continue; // an empty line does not count
        nIndent = std::min(nIndent, nBlank);
        if (!MarkAt(rLine, nBlank))
            bAll = false;
    }
    if (nIndent == SAL_MAX_INT32)
        return;
    std::vector<OUString> aLines;
    for (sal_Int32 i = nFirst; i <= nLast; ++i)
    {
        OUString aLine = m_aLines[i];
        if (aLine.trim().isEmpty())
        {
        }
        else if (bAll)
        {
            sal_Int32 nBlank = 0;
            while (aLine[nBlank] == ' ' || aLine[nBlank] == '\t')
                ++nBlank;
            sal_Int32 nCut = MarkAt(aLine, nBlank)->getLength();
            if (nBlank + nCut < aLine.getLength() && aLine[nBlank + nCut] == ' ')
                ++nCut;
            aLine = aLine.copy(0, nBlank) + aLine.copy(nBlank + nCut);
        }
        else
            aLine = aLine.copy(0, nIndent) + aMark + " " + aLine.copy(nIndent);
        aLines.push_back(aLine);
    }
    ReplaceLines(nFirst, nLast, aLines);
}

void CodeEditView::DuplicateLines()
{
    sal_Int32 nFirst, nLast;
    LineSpan(nFirst, nLast);
    OUStringBuffer aBlock;
    for (sal_Int32 i = nFirst; i <= nLast; ++i)
        aBlock.append("\n" + m_aLines[i]);
    const Position aCaret = m_aCaret;
    const Position aAnchor = m_aAnchor;
    const sal_Int32 nCount = nLast - nFirst + 1;
    m_bRect = false;
    const Position aEnd{ nLast, m_aLines[nLast].getLength() };
    Replace(Range{ aEnd, aEnd }, aBlock.makeStringAndClear(), true);
    // the copy is the one that is on
    m_aCaret = { aCaret.Line + nCount, aCaret.Column };
    m_aAnchor = { aAnchor.Line + nCount, aAnchor.Column };
    CaretMoved();
    ScrollInto(m_aCaret, false);
    Invalidate();
}

void CodeEditView::DeleteLines()
{
    sal_Int32 nFirst, nLast;
    LineSpan(nFirst, nLast);
    m_bRect = false;
    const sal_Int32 nLines = m_aLines.size();
    Range aRange;
    if (nLast + 1 < nLines)
        aRange = Range{ { nFirst, 0 }, { nLast + 1, 0 } };
    else if (nFirst > 0)
        aRange = Range{ { nFirst - 1, m_aLines[nFirst - 1].getLength() },
                        { nLast, m_aLines[nLast].getLength() } };
    else
        aRange = Range{ { 0, 0 }, { nLast, m_aLines[nLast].getLength() } };
    Replace(aRange, OUString(), true);
}

void CodeEditView::MoveLines(bool bUp)
{
    sal_Int32 nFirst, nLast;
    LineSpan(nFirst, nLast);
    if ((bUp && nFirst == 0) || (!bUp && static_cast<size_t>(nLast) + 1 >= m_aLines.size()))
        return;
    const Position aCaret = m_aCaret;
    const Position aAnchor = m_aAnchor;
    const sal_Int32 nFrom = bUp ? nFirst - 1 : nFirst;
    const sal_Int32 nTo = bUp ? nLast : nLast + 1;
    std::vector<OUString> aLines(m_aLines.begin() + nFrom, m_aLines.begin() + nTo + 1);
    if (bUp)
        std::rotate(aLines.begin(), aLines.begin() + 1, aLines.end());
    else
        std::rotate(aLines.begin(), aLines.end() - 1, aLines.end());
    ReplaceLines(nFrom, nTo, aLines);
    const sal_Int32 nDelta = bUp ? -1 : 1;
    m_aCaret = { aCaret.Line + nDelta, aCaret.Column };
    m_aAnchor = { aAnchor.Line + nDelta, aAnchor.Column };
    CaretMoved();
    ScrollInto(m_aCaret, false);
    Invalidate();
}

void CodeEditView::IndentLines(bool bOut)
{
    sal_Int32 nFirst, nLast;
    LineSpan(nFirst, nLast);
    const OUString aUnit = InsertSpaces ? OUString(u"                "_ustr.copy(0, TabWidth))
                                        : u"\t"_ustr;
    std::vector<OUString> aLines;
    bool bChanged = false;
    for (sal_Int32 i = nFirst; i <= nLast; ++i)
    {
        OUString aLine = m_aLines[i];
        if (!bOut)
        {
            if (!aLine.isEmpty())
            {
                aLine = aUnit + aLine;
                bChanged = true;
            }
        }
        else
        {
            sal_Int32 nCut = 0;
            if (!aLine.isEmpty() && aLine[0] == '\t')
                nCut = 1;
            else
                while (nCut < TabWidth && nCut < aLine.getLength() && aLine[nCut] == ' ')
                    ++nCut;
            if (nCut > 0)
            {
                aLine = aLine.copy(nCut);
                bChanged = true;
            }
        }
        aLines.push_back(aLine);
    }
    if (bChanged)
        ReplaceLines(nFirst, nLast, aLines);
}

void CodeEditView::GoToLine()
{
    if (!GetDrawingArea())
        return;
    std::unique_ptr<weld::Builder> xBuilder(
        Application::CreateBuilder(GetDrawingArea(), u"code/ui/gotolinedialog.ui"_ustr));
    std::unique_ptr<weld::Dialog> xDialog(xBuilder->weld_dialog(u"GoToLineDialog"_ustr));
    std::unique_ptr<weld::Entry> xLine(xBuilder->weld_entry(u"line"_ustr));
    xLine->set_text(OUString::number(m_aCaret.Line + 1));
    xLine->select_region(0, -1);
    xLine->grab_focus();
    if (xDialog->run() != RET_OK)
        return;
    const sal_Int32 nLine = xLine->get_text().trim().toInt32();
    if (nLine < 1)
        return;
    xDialog.reset();
    MoveCaret({ std::min<sal_Int32>(nLine - 1, m_aLines.size() - 1), 0 }, false);
    ScrollInto(m_aCaret, true);
    GrabFocus();
}

void CodeEditView::ShowPosition(sal_Int32 nLine, sal_Int32 nColumn)
{
    if (m_aLines.empty())
        return;
    // MoveCaret clamps both halves of the position to the line it lands on, so a
    // column past the end of a short line stops at that end rather than inventing
    // one.  No GrabFocus: unlike the dialog's answer, this one arrives while the
    // host is still putting the window together.
    MoveCaret({ std::max<sal_Int32>(0, nLine - 1), std::max<sal_Int32>(0, nColumn - 1) }, false);
    ScrollInto(m_aCaret, true);
}

// ---- the case of the text -------------------------------------------------

namespace
{
/// One way or the other, with the full Unicode mapping.  The office's own
/// "toAsciiUpperCase" would be a defect here: it leaves every character outside
/// ASCII as it is, so a text in Cyrillic would come back unchanged and the user
/// would think the command does nothing.  ICU is what the encoding reader in this
/// module already asks about the file's bytes, so it is already linked.
///
/// The locale is the system's own (a null name): Turkish text follows Turkish
/// rules, which is what a reader of that text expects.  Case does grow -- the sharp
/// s becomes "SS" -- so a too-small buffer is not an error but a second attempt.
OUString CaseOf(const OUString& rText, bool bUpper)
{
    const sal_Int32 nLength = rText.getLength();
    if (!nLength)
        return rText;

    const UChar* pSource = reinterpret_cast<const UChar*>(rText.getStr());
    std::vector<UChar> aBuffer(static_cast<size_t>(nLength) * 2 + 4);
    UErrorCode eCode = U_ZERO_ERROR;
    const sal_Int32 nWritten = bUpper
                                   ? u_strToUpper(aBuffer.data(),
                                                  static_cast<int32_t>(aBuffer.size()), pSource,
                                                  nLength, nullptr, &eCode)
                                   : u_strToLower(aBuffer.data(),
                                                  static_cast<int32_t>(aBuffer.size()), pSource,
                                                  nLength, nullptr, &eCode);
    if (eCode == U_BUFFER_OVERFLOW_ERROR || eCode == U_STRING_NOT_TERMINATED_WARNING)
    {
        aBuffer.resize(static_cast<size_t>(nWritten) + 1);
        eCode = U_ZERO_ERROR;
        const sal_Int32 nAgain = bUpper
                                     ? u_strToUpper(aBuffer.data(),
                                                    static_cast<int32_t>(aBuffer.size()), pSource,
                                                    nLength, nullptr, &eCode)
                                     : u_strToLower(aBuffer.data(),
                                                    static_cast<int32_t>(aBuffer.size()), pSource,
                                                    nLength, nullptr, &eCode);
        if (U_FAILURE(eCode))
            return rText;
        return OUString(reinterpret_cast<const sal_Unicode*>(aBuffer.data()), nAgain);
    }
    if (U_FAILURE(eCode))
        return rText;
    return OUString(reinterpret_cast<const sal_Unicode*>(aBuffer.data()), nWritten);
}

/// The other way round, letter by letter -- the one case operation that has to
/// look at each character, and the one that needs no words around it to know what
/// it means.  Code points, not code units: a mapped letter can be outside the
/// Basic Multilingual Plane (the mathematical letter forms have case), so the
/// result goes back through UTF-16 rather than into one sal_Unicode.
OUString InvertCaseOf(const OUString& rText)
{
    OUStringBuffer aBuffer;
    const sal_Int32 nLength = rText.getLength();
    const UChar* pSource = reinterpret_cast<const UChar*>(rText.getStr());
    for (int32_t nAt = 0; nAt < nLength;)
    {
        UChar32 nChar = 0;
        U16_NEXT(pSource, nAt, nLength, nChar);
        UChar32 nMapped = nChar;
        if (u_isupper(nChar))
            nMapped = u_tolower(nChar);
        else if (u_islower(nChar))
            nMapped = u_toupper(nChar);
        if (nMapped == nChar)
        {
            // Not a letter at all: digits, punctuation, spacing -- as it was.
            aBuffer.append(rText.copy(nAt - U16_LENGTH(nChar), U16_LENGTH(nChar)));
            continue;
        }
        UChar aUnits[2] = { 0, 0 };
        bool bOverflow = false;
        int32_t nWritten = 0;
        U16_APPEND(aUnits, nWritten, 2, nMapped, bOverflow);
        for (int32_t i = 0; !bOverflow && i < nWritten; ++i)
            aBuffer.append(reinterpret_cast<const sal_Unicode*>(aUnits)[i]);
    }
    return aBuffer.makeStringAndClear();
}
}

void CodeEditView::ChangeCase(CaseKind eKind)
{
    CloseCompletion();
    if (m_bRect)
    {
        // A block is no one range the document can be asked about, but the case of
        // every line's piece of it is, which is what a block selection in an editor
        // is for: the same columns of every line, worked on one line at a time.  A
        // line that stops short of the block has nothing of it and is left alone.
        const sal_Int32 nLeft = RectLeft();
        const sal_Int32 nRight = RectRight();
        if (nLeft == nRight)
            return; // nothing between the edges: no piece to work on
        std::vector<OUString> aParts;
        for (sal_Int32 nLine = RectFirstLine(); nLine <= RectLastLine(); ++nLine)
        {
            const OUString& rLine = m_aLines[nLine];
            const sal_Int32 nStart = ColumnOfVisual(rLine, nLeft);
            const sal_Int32 nEnd = ColumnOfVisual(rLine, nRight);
            const OUString aOld = rLine.copy(nStart, nEnd - nStart);
            aParts.push_back(eKind == CaseKind::Invert
                                 ? InvertCaseOf(aOld)
                                 : CaseOf(aOld, eKind == CaseKind::Upper));
        }
        // RectReplace undoes the lines as one step and leaves the block selected.
        RectReplace(nLeft, nRight, aParts, nRight);
        return;
    }

    // Nothing selected means the word the caret stands in, which is what users of a
    // tabbed editor expect the command to work on, and what makes it usable without
    // reaching for the mouse first.
    if (!HasSelection())
        SelectWordAt(m_aCaret);
    const Range aRange = Selection();
    if (aRange.Start == aRange.End)
        return; // nowhere to work

    const OUString aOld = TextIn(aRange);
    const OUString aNew = eKind == CaseKind::Invert ? InvertCaseOf(aOld)
                                                    : CaseOf(aOld, eKind == CaseKind::Upper);
    if (aOld == aNew)
        return; // already this case: nothing to record, nothing to undo

    Replace(aRange, aNew, true);
    // Replace leaves the caret at the end with nothing selected; the text that was
    // just changed is the thing to look at and to do it again over.
    m_aAnchor = aRange.Start;
    m_aCaret = aRange.End;
    m_nWantedColumn = VisualColumn(m_aLines[m_aCaret.Line], m_aCaret.Column);
    Invalidate();
    CaretMoved();
}

// ---- brackets -------------------------------------------------------------

// The bracket at or just before the caret and the one it pairs with.
bool CodeEditView::FindMatchingBracket(Position& rBracket, Position& rMatch) const
{
    const OUString& rLine = m_aLines[m_aCaret.Line];
    auto bracketAt = [&](sal_Int32 nColumn) -> sal_Unicode
    {
        if (nColumn < 0 || nColumn >= rLine.getLength())
            return 0;
        const sal_Unicode c = rLine[nColumn];
        return (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}') ? c : 0;
    };
    sal_Int32 nColumn = m_aCaret.Column;
    sal_Unicode cBracket = bracketAt(nColumn);
    if (!cBracket)
    {
        --nColumn;
        cBracket = bracketAt(nColumn);
    }
    if (!cBracket)
        return false;
    rBracket = { m_aCaret.Line, nColumn };
    if (!InCode({ rBracket.Line, rBracket.Column + 1 }))
        return false;
    const bool bForward = cBracket == '(' || cBracket == '[' || cBracket == '{';
    const sal_Unicode cPair = cBracket == '(' ? ')' : cBracket == ')' ? '(' : cBracket == '['   ? ']'
                              : cBracket == ']' ? '[' : cBracket == '{' ? '}' : '{';
    sal_Int32 nDepth = 0;
    sal_Int32 nBudget = 20000; // characters; a bracket far away is not worth the wait
    sal_Int32 nLine = rBracket.Line;
    sal_Int32 nPos = rBracket.Column;
    const sal_Int32 nStep = bForward ? 1 : -1;
    while (--nBudget >= 0)
    {
        nPos += nStep;
        if (nPos < 0 || nPos >= m_aLines[nLine].getLength())
        {
            // on to the next line that has anything in it
            do
            {
                nLine += nStep;
                if (nLine < 0 || static_cast<size_t>(nLine) >= m_aLines.size())
                    return false;
            } while (m_aLines[nLine].isEmpty());
            nPos = bForward ? 0 : m_aLines[nLine].getLength() - 1;
        }
        const sal_Unicode c = m_aLines[nLine][nPos];
        if ((c != cBracket && c != cPair) || !InCode({ nLine, nPos + 1 }))
            continue;
        if (c == cBracket)
            ++nDepth;
        else if (nDepth-- == 0)
        {
            rMatch = { nLine, nPos };
            return true;
        }
    }
    return false;
}

// Typing a bracket or a quote: the pair, with the caret between; typing the
// closing one where it already is steps over it.  True if the key was used.
bool CodeEditView::TryAutoClose(sal_Unicode cChar)
{
    if (m_bRect || HasSelection())
        return false;
    const OUString& rLine = m_aLines[m_aCaret.Line];
    const sal_Unicode cNext = m_aCaret.Column < rLine.getLength() ? rLine[m_aCaret.Column] : 0;
    const sal_Unicode cPrev = m_aCaret.Column > 0 ? rLine[m_aCaret.Column - 1] : 0;
    if ((cChar == ')' || cChar == ']' || cChar == '}' || cChar == '"' || cChar == '\'')
        && cNext == cChar)
    {
        MoveCaret({ m_aCaret.Line, m_aCaret.Column + 1 }, false);
        return true;
    }
    sal_Unicode cClose = 0;
    switch (cChar)
    {
        case '(':
            cClose = ')';
            break;
        case '[':
            cClose = ']';
            break;
        case '{':
            cClose = '}';
            break;
        case '"':
        case '\'':
            // a quote after a word is an apostrophe or the end of a string
            if (!IsWordChar(cPrev) && cPrev != cChar && InCode(m_aCaret))
                cClose = cChar;
            break;
        default:
            break;
    }
    // before a word the pair would only be in the way
    if (!cClose || IsWordChar(cNext) || (cChar != '"' && cChar != '\'' && !InCode(m_aCaret)))
        return false;
    InsertText(OUString(cChar) + OUString(cClose), false);
    MoveCaret({ m_aCaret.Line, m_aCaret.Column - 1 }, false);
    return true;
}

OUString CodeEditView::WordAtCaret() const
{
    if (m_bRect || HasSelection())
        return OUString();
    const OUString& rLine = m_aLines[m_aCaret.Line];
    sal_Int32 nStart = std::min(m_aCaret.Column, rLine.getLength());
    sal_Int32 nEnd = nStart;
    while (nStart > 0 && IsWordChar(rLine[nStart - 1]))
        --nStart;
    while (nEnd < rLine.getLength() && IsWordChar(rLine[nEnd]))
        ++nEnd;
    if (nEnd - nStart < 2 || rtl::isAsciiDigit(rLine[nStart]))
        return OUString();
    return rLine.copy(nStart, nEnd - nStart);
}

// ---- diagnostics ----------------------------------------------------------

// What was at a range moves the diagnostics that lay after it and drops those
// that touched it; the analysis soon says the rest.
void CodeEditView::ShiftDiagnostics(const Range& rRange, const OUString& rNewText)
{
    if (m_aDiagnostics.empty())
        return;
    const Position aEndNew = EndOf(rRange.Start, rNewText);
    const sal_Int32 nLineDelta = aEndNew.Line - rRange.End.Line;
    std::vector<Diagnostic> aNew;
    for (Diagnostic aDiagnostic : m_aDiagnostics)
    {
        const Position& rAt = aDiagnostic.aStart;
        if (Before(rAt, rRange.Start))
        {
            // a word that ends in the edit is changed by it
            if (rAt.Line == rRange.Start.Line && rAt.Column + 1 >= rRange.Start.Column
                && !rNewText.isEmpty())
                continue;
            aNew.push_back(std::move(aDiagnostic));
        }
        else if (!Before(rAt, rRange.End))
        {
            aDiagnostic.aStart.Line += nLineDelta;
            if (rAt.Line == rRange.End.Line)
                aDiagnostic.aStart.Column += aEndNew.Column - rRange.End.Column;
            aNew.push_back(std::move(aDiagnostic));
        }
    }
    m_aDiagnostics = std::move(aNew);
}

IMPL_LINK_NOARG(CodeEditView, DiagnosticsTimerHdl, Timer*, void) { StartDiagnostics(); }

void CodeEditView::StartDiagnostics()
{
    OUString aUrl, aText;
    sal_Int32 nVersion;
    try
    {
        aUrl = m_xDocument->getUrl();
        aText = m_xDocument->getText();
        nVersion = m_xDocument->getVersion();
    }
    catch (const uno::Exception&)
    {
        return;
    }
    {
        std::scoped_lock aGuard(m_xAsync->aMutex);
        if (m_xAsync->bDiagRunning)
        {
            // one analysis at a time; the next one starts when it is done
            m_aDiagnosticsTimer.Start();
            return;
        }
        m_xAsync->bDiagRunning = true;
    }
    m_nDiagnosticsVersion = nVersion;
    std::thread(
        [xAsync = m_xAsync, xNotifier = m_xNotifier, aUrl, aText, nVersion]
        {
            std::vector<Diagnostic> aFound;
            try
            {
                auto xContext = comphelper::getProcessComponentContext();
                auto xAnalyzer
                    = css::code::syntax::theSyntaxAnalyzers::get(xContext)->findAnalyzer(aUrl);
                if (xAnalyzer.is())
                {
                    const css::code::syntax::ParseResult aResult
                        = xAnalyzer->parseText(aUrl, aText);
                    const OUString aPath = PathOf(aUrl);
                    for (const auto& rDiagnostic : aResult.Diagnostics)
                    {
                        // notes and hints are not underlined; what an include
                        // complains about is not this file's
                        if (rDiagnostic.Level < css::code::core::Severity_WARNING)
                            continue;
                        if (!rDiagnostic.Url.isEmpty() && PathOf(rDiagnostic.Url) != aPath)
                            continue;
                        Diagnostic aDiagnostic;
                        aDiagnostic.aStart = rDiagnostic.Location;
                        aDiagnostic.eLevel = rDiagnostic.Level;
                        aDiagnostic.aMessage = rDiagnostic.Message;
                        aFound.push_back(std::move(aDiagnostic));
                    }
                }
            }
            catch (const uno::Exception& rException)
            {
                SAL_WARN("code", "diagnostics failed: " << rException.Message);
            }
            {
                std::scoped_lock aGuard(xAsync->aMutex);
                xAsync->bDiagRunning = false;
                xAsync->bDiag = true;
                xAsync->nDiagVersion = nVersion;
                xAsync->aDiag = std::move(aFound);
            }
            xNotifier->Notify();
        })
        .detach();
}

// Main thread: takes what the threads left.
void CodeEditView::ApplyAsync()
{
    bool bDiag, bComp, bSig;
    sal_uInt64 nSigTicket;
    Position aSigParen;
    css::code::complete::SignatureHelp aSig;
    sal_Int32 nDiagVersion;
    std::vector<Diagnostic> aDiag;
    sal_uInt64 nTicket;
    Position aStart;
    css::code::complete::CompletionResult aComp;
    {
        std::scoped_lock aGuard(m_xAsync->aMutex);
        bDiag = std::exchange(m_xAsync->bDiag, false);
        nDiagVersion = m_xAsync->nDiagVersion;
        aDiag = std::move(m_xAsync->aDiag);
        bComp = std::exchange(m_xAsync->bComp, false);
        nTicket = m_xAsync->nCompTicket;
        aStart = m_xAsync->aCompStart;
        aComp = std::move(m_xAsync->aComp);
        bSig = std::exchange(m_xAsync->bSig, false);
        nSigTicket = m_xAsync->nSigTicket;
        aSigParen = m_xAsync->aSigParen;
        aSig = std::move(m_xAsync->aSig);
    }
    if (bSig && nSigTicket == m_nSigTicket)
    {
        CallAtCaret aCall;
        // still in the call it was asked for
        if (aSig.Signatures.hasElements() && FindCall(aCall) && aCall.aParen.Line == aSigParen.Line
            && aCall.aParen.Column == aSigParen.Column)
        {
            m_aSignatures.assign(aSig.Signatures.begin(), aSig.Signatures.end());
            m_aSigParen = aSigParen;
            m_nSigParameter = aCall.nParameter;
            m_bSigActive = true;
            Invalidate();
        }
    }
    if (bDiag)
    {
        sal_Int32 nVersion = -1;
        try
        {
            nVersion = m_xDocument->getVersion();
        }
        catch (const uno::Exception&)
        {
        }
        if (nDiagVersion == nVersion)
        {
            m_aDiagnostics = std::move(aDiag);
            Invalidate();
        }
        else
            m_aDiagnosticsTimer.Start(); // the text moved on meanwhile
    }
    if (bComp && nTicket == m_nCompTicket)
    {
        m_bCompPending = false;
        // still where the word began, and nothing but the word typed since
        bool bFits = aStart.Line == m_aCaret.Line && m_aCaret.Column >= aStart.Column;
        for (sal_Int32 i = aStart.Column; bFits && i < m_aCaret.Column; ++i)
            bFits = IsWordChar(m_aLines[m_aCaret.Line][i]);
        if (bFits && aComp.Items.hasElements())
        {
            m_aCompAll.assign(aComp.Items.begin(), aComp.Items.end());
            m_aCompStart = aStart;
            m_bCompActive = true;
            UpdateCompletionFilter();
        }
    }
}

OUString CodeEditView::RequestHelp(tools::Rectangle& rHelpArea)
{
    if (!m_bFontMeasured || m_aDiagnostics.empty())
        return OUString();
    const Position aAt = PositionAt(rHelpArea.TopLeft());
    OUStringBuffer aText;
    for (const Diagnostic& rDiagnostic : m_aDiagnostics)
    {
        if (rDiagnostic.aStart.Line != aAt.Line)
            continue;
        const OUString& rLine = m_aLines[aAt.Line];
        sal_Int32 nEnd = rDiagnostic.aStart.Column;
        while (nEnd < rLine.getLength() && IsWordChar(rLine[nEnd]))
            ++nEnd;
        nEnd = std::max(nEnd, rDiagnostic.aStart.Column + 1);
        if (aAt.Column < rDiagnostic.aStart.Column || aAt.Column >= nEnd)
            continue;
        if (!aText.isEmpty())
            aText.append('\n');
        aText.append(rDiagnostic.aMessage);
    }
    return aText.makeStringAndClear();
}

// ---- completion -----------------------------------------------------------

bool CodeEditView::IsWordChar(sal_Unicode c) const
{
    return c == '_' || rtl::isAsciiAlphanumeric(c) || c > 0x7F;
}

CodeEditView::Position CodeEditView::WordStart(const Position& rPosition) const
{
    const OUString& rLine = m_aLines[rPosition.Line];
    sal_Int32 nColumn = std::min(rPosition.Column, rLine.getLength());
    while (nColumn > 0 && IsWordChar(rLine[nColumn - 1]))
        --nColumn;
    return { rPosition.Line, nColumn };
}

// Not in a comment or a string: there the words are prose.
bool CodeEditView::InCode(const Position& rPosition) const
{
    if (rPosition.Line < 0)
        return true;
    if (static_cast<size_t>(rPosition.Line) < m_aProtectedRanges.size())
        for (const auto& rRange : m_aProtectedRanges[rPosition.Line])
            if (rPosition.Column > rRange.first && rPosition.Column <= rRange.second)
                return false;
    if (static_cast<size_t>(rPosition.Line) >= m_aTokens.size())
        return true;
    for (const SemanticToken& rToken : m_aTokens[rPosition.Line])
        if ((rToken.Kind == SemanticTokenKind_COMMENT || rToken.Kind == SemanticTokenKind_STRING)
            && rPosition.Column > rToken.Start.Column
            && rPosition.Column <= rToken.Start.Column + rToken.Length)
            return false;
    return true;
}

void CodeEditView::RequestCompletion(const Position& rStart, bool /*bDelay*/)
{
    m_bCompPending = true;
    m_aCompPendingStart = rStart;
    const sal_uInt64 nTicket = ++m_nCompTicket;
    OUString aUrl, aText;
    try
    {
        aUrl = m_xDocument->getUrl();
        aText = m_xDocument->getText();
    }
    catch (const uno::Exception&)
    {
        return;
    }
    std::thread(
        [xAsync = m_xAsync, xNotifier = m_xNotifier, aUrl, aText, rStart, nTicket]
        {
            css::code::complete::CompletionResult aResult;
            try
            {
                css::code::complete::CompletionRequest aRequest;
                aRequest.Url = aUrl;
                aRequest.Position = rStart;
                aRequest.Text = aText;
                aResult = css::code::complete::theCompletionController::get(
                              comphelper::getProcessComponentContext())
                              ->complete(aRequest);
            }
            catch (const uno::Exception& rException)
            {
                SAL_WARN("code", "completion failed: " << rException.Message);
            }
            {
                std::scoped_lock aGuard(xAsync->aMutex);
                xAsync->bComp = true;
                xAsync->nCompTicket = nTicket;
                xAsync->aCompStart = rStart;
                xAsync->aComp = std::move(aResult);
            }
            xNotifier->Notify();
        })
        .detach();
}

void CodeEditView::CloseCompletion()
{
    ++m_nCompTicket; // an answer on its way is no longer wanted
    m_bCompPending = false;
    if (!m_bCompActive)
        return;
    m_bCompActive = false;
    m_aCompAll.clear();
    m_aCompShown.clear();
    Invalidate();
}

// The proposals that begin with what is typed since the word began, in the
// provider's order.
void CodeEditView::UpdateCompletionFilter()
{
    if (!m_bCompActive)
        return;
    if (m_aCaret.Line != m_aCompStart.Line || m_aCaret.Column < m_aCompStart.Column)
    {
        CloseCompletion();
        return;
    }
    const OUString aPrefix = m_aLines[m_aCaret.Line]
                                 .copy(m_aCompStart.Column, m_aCaret.Column - m_aCompStart.Column)
                                 .toAsciiLowerCase();
    m_aCompShown.clear();
    for (size_t i = 0; i < m_aCompAll.size(); ++i)
        if (aPrefix.isEmpty() || m_aCompAll[i].InsertText.toAsciiLowerCase().startsWith(aPrefix))
            m_aCompShown.push_back(i);
    if (m_aCompShown.empty())
    {
        CloseCompletion();
        return;
    }
    m_nCompSelected = 0;
    m_nCompTop = 0;
    Invalidate();
}

void CodeEditView::CompletionAfterTyping(sal_Unicode cChar)
{
    if (m_bRect)
        return;
    if (IsWordChar(cChar))
    {
        if (m_bCompActive)
        {
            UpdateCompletionFilter();
            return;
        }
        const Position aStart = WordStart(m_aCaret);
        if (m_bCompPending && m_aCompPendingStart.Line == aStart.Line
            && m_aCompPendingStart.Column == aStart.Column)
            return;
        const OUString& rLine = m_aLines[m_aCaret.Line];
        if (m_aCaret.Column - aStart.Column >= 3 && !rtl::isAsciiDigit(rLine[aStart.Column])
            && InCode(m_aCaret))
            RequestCompletion(aStart, false);
        return;
    }
    const OUString& rLine = m_aLines[m_aCaret.Line];
    const sal_Int32 nBefore = m_aCaret.Column - 2;
    const bool bTrigger = cChar == '.'
                          || (cChar == '>' && nBefore >= 0 && rLine[nBefore] == '-')
                          || (cChar == ':' && nBefore >= 0 && rLine[nBefore] == ':');
    CloseCompletion();
    if (bTrigger && InCode(m_aCaret))
        RequestCompletion(m_aCaret, false);
    if (cChar == ',' || cChar == '(')
        RequestSignatureHelp();
}

void CodeEditView::AcceptCompletion()
{
    if (!m_bCompActive || m_aCompShown.empty())
        return;
    const OUString aText = m_aCompAll[m_aCompShown[m_nCompSelected]].InsertText;
    const Range aRange{ m_aCompStart, m_aCaret };
    CloseCompletion();
    Replace(aRange, aText, true);
}

void CodeEditView::MoveCompletionSelection(sal_Int32 nDelta)
{
    const sal_Int64 nCount = m_aCompShown.size();
    sal_Int64 nNew = static_cast<sal_Int64>(m_nCompSelected) + nDelta;
    nNew = std::clamp<sal_Int64>(nNew, 0, nCount - 1);
    m_nCompSelected = nNew;
    constexpr size_t Rows = 10;
    if (m_nCompSelected < m_nCompTop)
        m_nCompTop = m_nCompSelected;
    else if (m_nCompSelected >= m_nCompTop + Rows)
        m_nCompTop = m_nCompSelected - Rows + 1;
    Invalidate();
}

tools::Rectangle CodeEditView::CompletionRect() const
{
    constexpr size_t Rows = 10;
    const tools::Long nTop = m_xScroll->vadjustment_get_value();
    const Size aSize = GetOutputSizePixel();
    sal_Int32 nChars = 20;
    for (size_t nIndex : m_aCompShown)
    {
        const auto& rItem = m_aCompAll[nIndex];
        nChars = std::max(nChars, rItem.Label.getLength() + 2 + rItem.Detail.getLength());
    }
    nChars = std::min(nChars, 70);
    const tools::Long nWidth = std::min<tools::Long>(nChars * m_nCharWidth + 2 * Padding, aSize.Width());
    const tools::Long nHeight = std::min(m_aCompShown.size(), Rows) * m_nLineHeight + 2;
    tools::Long nX = ColumnX(m_aLines[m_aCompStart.Line], m_aCompStart.Column) - Padding;
    nX = std::clamp<tools::Long>(nX, 0, std::max<tools::Long>(0, aSize.Width() - nWidth));
    const sal_Int32 nStartRow = std::max<sal_Int32>(0, RowOfLine(m_aCompStart.Line));
    tools::Long nY = (nStartRow + 1) * m_nLineHeight - nTop;
    if (nY + nHeight > aSize.Height() && nY - m_nLineHeight - nHeight >= 0)
        nY -= m_nLineHeight + nHeight; // above the line
    return tools::Rectangle(Point(nX, nY), Size(nWidth, nHeight));
}

// ---- signature help ------------------------------------------------------

// The call the caret stands in: the nearest opening parenthesis before it
// that is not closed by then, outside comments and strings, with the
// function's name before it.
bool CodeEditView::FindCall(CallAtCaret& rCall) const
{
    sal_Int32 nLine = m_aCaret.Line;
    sal_Int32 nPos = m_aCaret.Column;
    sal_Int32 nDepth = 0;
    sal_Int32 nCommas = 0;
    sal_Int32 nBudget = 4000;
    while (--nBudget >= 0)
    {
        --nPos;
        if (nPos < 0)
        {
            // on to the previous line
            if (--nLine < 0)
                return false;
            nPos = m_aLines[nLine].getLength();
            continue;
        }
        const sal_Unicode c = m_aLines[nLine][nPos];
        if (c != '(' && c != ')' && c != '[' && c != ']' && c != '{' && c != '}' && c != ','
            && c != ';')
            continue;
        if (!InCode({ nLine, nPos + 1 }))
            continue;
        if (c == ')' || c == ']' || c == '}')
            ++nDepth;
        else if (c == ',')
        {
            if (nDepth == 0)
                ++nCommas;
        }
        else if (c == ';')
        {
            if (nDepth == 0)
                return false;
        }
        else if (nDepth > 0)
            --nDepth;
        else if (c != '(')
            return false; // an opening bracket or brace that is not a call's
        else
        {
            // the function's name: a word, or a template's end, before it
            sal_Int32 nBefore = nPos - 1;
            while (nBefore >= 0 && (m_aLines[nLine][nBefore] == ' ' || m_aLines[nLine][nBefore] == '\t'))
                --nBefore;
            if (nBefore < 0 || (!IsWordChar(m_aLines[nLine][nBefore]) && m_aLines[nLine][nBefore] != '>'))
                return false;
            rCall.aParen = { nLine, nPos };
            rCall.aAsk = Position{ nLine, nPos + 1 }; // just after the parenthesis
            rCall.nParameter = nCommas;
            return true;
        }
    }
    return false;
}

void CodeEditView::RequestSignatureHelp()
{
    CallAtCaret aCall;
    if (m_bRect || !FindCall(aCall))
        return;
    const sal_uInt64 nTicket = ++m_nSigTicket;
    OUString aUrl, aText;
    try
    {
        aUrl = m_xDocument->getUrl();
        aText = m_xDocument->getText();
    }
    catch (const uno::Exception&)
    {
        return;
    }
    std::thread(
        [xAsync = m_xAsync, xNotifier = m_xNotifier, aUrl, aText, aCall, nTicket]
        {
            css::code::complete::SignatureHelp aResult;
            try
            {
                css::code::complete::CompletionRequest aRequest;
                aRequest.Url = aUrl;
                aRequest.Position = aCall.aAsk;
                aRequest.Text = aText;
                aResult = css::code::complete::theCompletionController::get(
                              comphelper::getProcessComponentContext())
                              ->getSignatureHelp(aRequest);
            }
            catch (const uno::Exception& rException)
            {
                SAL_WARN("code", "signature help failed: " << rException.Message);
            }
            {
                std::scoped_lock aGuard(xAsync->aMutex);
                xAsync->bSig = true;
                xAsync->nSigTicket = nTicket;
                xAsync->aSigParen = aCall.aParen;
                xAsync->aSig = std::move(aResult);
            }
            xNotifier->Notify();
        })
        .detach();
}

void CodeEditView::CloseSignatureHelp()
{
    ++m_nSigTicket; // an answer on its way is no longer wanted
    if (!m_bSigActive)
        return;
    m_bSigActive = false;
    m_aSignatures.clear();
    Invalidate();
}

// The caret moved or the text changed: the help stays while the caret is in
// the call it is for, and follows it from one parameter to the next.
void CodeEditView::UpdateSignatureHelp()
{
    if (!m_bSigActive)
        return;
    CallAtCaret aCall;
    if (!FindCall(aCall) || aCall.aParen.Line != m_aSigParen.Line
        || aCall.aParen.Column != m_aSigParen.Column)
    {
        CloseSignatureHelp();
        return;
    }
    if (aCall.nParameter != m_nSigParameter)
    {
        m_nSigParameter = aCall.nParameter;
        Invalidate();
    }
}

// The overload shown: the first that has the parameter being typed.
size_t CodeEditView::SignatureShown() const
{
    for (size_t i = 0; i < m_aSignatures.size(); ++i)
        if (m_aSignatures[i].Parameters.getLength() > m_nSigParameter)
            return i;
    return 0;
}

tools::Rectangle CodeEditView::SignatureRect() const
{
    const css::code::complete::Signature& rSignature = m_aSignatures[SignatureShown()];
    const tools::Long nTop = m_xScroll->vadjustment_get_value();
    const Size aSize = GetOutputSizePixel();
    sal_Int32 nChars = rSignature.Label.getLength() + 2;
    if (m_aSignatures.size() > 1)
        nChars += 6;
    const sal_Int32 nDocChars = std::min<sal_Int32>(rSignature.Documentation.getLength() + 2, 80);
    const tools::Long nWidth = std::min<tools::Long>(
        std::max(nChars, nDocChars) * m_nCharWidth + 2 * Padding, aSize.Width());
    const tools::Long nRows = rSignature.Documentation.isEmpty() ? 1 : 2;
    const tools::Long nHeight = nRows * m_nLineHeight + 2;
    tools::Long nX = ColumnX(m_aLines[m_aSigParen.Line], m_aSigParen.Column) - Padding;
    nX = std::clamp<tools::Long>(nX, 0, std::max<tools::Long>(0, aSize.Width() - nWidth));
    // above the line the caret is on, below it if there is no room
    sal_Int32 nCaretRow = RowOfLine(m_aCaret.Line);
    if (nCaretRow < 0)
        nCaretRow = std::max<sal_Int32>(0, RowOfLine(m_aSigParen.Line));
    tools::Long nY = nCaretRow * m_nLineHeight - nTop - nHeight;
    if (nY < 0)
        nY = (nCaretRow + 1) * m_nLineHeight - nTop;
    return tools::Rectangle(Point(nX, nY), Size(nWidth, nHeight));
}

// ---- drawing --------------------------------------------------------------

void CodeEditView::Paint(vcl::RenderContext& rRenderContext, const tools::Rectangle&)
{
    const StyleSettings& rStyle = Application::GetSettings().GetStyleSettings();
    const bool bFirst = !m_bFontMeasured;
    MeasureFont(rRenderContext);
    if (bFirst)
    {
        ConfigureScrollBars();
        if (m_nZoomTopLine >= 0)
        {
            // the zoom changed the size of a line: the same lines stay in view
            sal_Int32 nZoomRow = RowOfLine(m_nZoomTopLine);
            if (nZoomRow < 0)
            {
                auto it = std::lower_bound(m_aVisibleLines.begin(), m_aVisibleLines.end(),
                                           m_nZoomTopLine);
                nZoomRow = it != m_aVisibleLines.end()
                               ? static_cast<sal_Int32>(it - m_aVisibleLines.begin())
                               : std::max<sal_Int32>(0, RowCount() - 1);
            }
            m_xScroll->vadjustment_set_value(nZoomRow * m_nLineHeight);
            m_xScroll->hadjustment_set_value(m_nZoomLeftColumn * m_nCharWidth);
            m_nZoomTopLine = -1;
            SyncHScroll();
        }
        if (m_bRevealPending)
        {
            m_bRevealPending = false;
            ScrollInto(m_aCaret, true);
        }
    }
    rRenderContext.SetFont(m_aFont);

    const Size aSize = GetOutputSizePixel();
    const Palette aPalette = PaletteFor(rStyle.GetFieldColor().IsDark());
    const tools::Long nGutter = GutterWidth();

    rRenderContext.SetLineColor();
    rRenderContext.SetFillColor(rStyle.GetFieldColor());
    rRenderContext.DrawRect(tools::Rectangle(Point(0, 0), aSize));

    const tools::Long nTop = m_xScroll->vadjustment_get_value();
    const tools::Long nLeft = m_xScroll->hadjustment_get_value();
    const sal_Int32 nFirstRow = static_cast<sal_Int32>(nTop / m_nLineHeight);
    const sal_Int32 nLastRow = std::min<sal_Int32>(RowCount() - 1,
                                                   (nTop + aSize.Height()) / m_nLineHeight);

    // the line the program stands stopped at
    const sal_Int32 nExecRow = RowOfLine(m_nExecutionLine);
    if (nExecRow >= nFirstRow && nExecRow <= nLastRow)
    {
        rRenderContext.SetFillColor(rStyle.GetFieldColor().IsDark() ? Color(0x5A, 0x4A, 0x00)
                                                                    : Color(0xFF, 0xEE, 0x62));
        rRenderContext.DrawRect(tools::Rectangle(Point(nGutter, nExecRow * m_nLineHeight - nTop),
                                                 Size(aSize.Width() - nGutter, m_nLineHeight)));
    }

    const sal_Int32 nHighlightRow = RowOfLine(m_aCaret.Line);
    if (CurrentLineHighlight != VisualSettings::CurrentLineOff
        && nHighlightRow >= nFirstRow && nHighlightRow <= nLastRow)
    {
        const tools::Rectangle aLineRect(
            Point(nGutter, nHighlightRow * m_nLineHeight - nTop),
            Size(aSize.Width() - nGutter, m_nLineHeight));
        if (CurrentLineHighlight == VisualSettings::CurrentLineFill)
        {
            rRenderContext.SetLineColor();
            rRenderContext.SetFillColor(rStyle.GetFieldColor().IsDark() ? Color(0x3E, 0x3A, 0x1E)
                                                                        : Color(0xFF, 0xF7, 0xC2));
            rRenderContext.DrawRect(aLineRect);
        }
        else
        {
            Color aBorder = rStyle.GetHighlightColor();
            aBorder.Merge(rStyle.GetFieldColor(), 70);
            rRenderContext.SetFillColor();
            rRenderContext.SetLineColor(aBorder);
            rRenderContext.DrawRect(aLineRect);
        }
    }

    if (m_bFoldingEnabled && FoldGuideStyle != VisualSettings::FoldGuidesOff)
    {
        Color aGuide = rStyle.GetDisableColor();
        aGuide.Merge(rStyle.GetFieldColor(), 80);
        rRenderContext.SetFillColor(aGuide);
        rRenderContext.SetClipRegion(vcl::Region(tools::Rectangle(Point(nGutter, 0), aSize)));
        const tools::Long nDash = std::max<tools::Long>(2, m_nLineHeight / 4);
        const tools::Long nGap = std::max<tools::Long>(2, m_nLineHeight / 5);
        const tools::Long nPeriod = nDash + nGap;
        const bool bUnderSymbol = FoldGuideStyle == VisualSettings::FoldGuidesUnderSymbol;
        for (const FoldRange& rFold : m_aFolds)
        {
            if (rFold.bFolded)
                continue;
            const sal_Int32 nStartRow = RowOfLine(rFold.nStart);
            const sal_Int32 nEndRow = RowOfLine(rFold.nEnd);
            if (nStartRow < 0 || nEndRow < 0 || nEndRow < nFirstRow || nStartRow > nLastRow)
                continue;
            const sal_Int32 nIndent = IndentWidthOf(m_aLines[rFold.nStart], TabWidth);
            tools::Long nX = nGutter + Padding + nIndent * m_nCharWidth - nLeft;
            if (bUnderSymbol)
                nX += m_nCharWidth / 2;
            else
                nX -= std::max<tools::Long>(1, m_nCharWidth / 2);
            if (nX < nGutter || nX >= aSize.Width())
                continue;
            tools::Long nDocTop = nStartRow * m_nLineHeight;
            tools::Long nDocBottom = (nEndRow + 1) * m_nLineHeight;
            if (bUnderSymbol)
            {
                // Below the header's symbol; above a closing bracket that owns its
                // own line, otherwise to the bottom of the last line of the block.
                nDocTop += m_nLineHeight;
                if (StartsWithClosingToken(m_aLines[rFold.nEnd]))
                    nDocBottom -= m_nLineHeight;
            }
            if (nDocBottom <= nDocTop)
                continue;
            const tools::Long nVisibleTop = std::max(nDocTop, nTop);
            const tools::Long nVisibleBottom = std::min(nDocBottom, nTop + aSize.Height());
            if (nVisibleBottom <= nVisibleTop)
                continue;
            const tools::Long nFirstAt
                = nDocTop + ((nVisibleTop - nDocTop) / nPeriod) * nPeriod;
            for (tools::Long nAt = nFirstAt; nAt < nVisibleBottom; nAt += nPeriod)
            {
                const tools::Long nFrom = std::max(nAt, nVisibleTop);
                const tools::Long nTo = std::min(nAt + nDash, nVisibleBottom);
                if (nTo > nFrom)
                    rRenderContext.DrawRect(tools::Rectangle(Point(nX, nFrom - nTop),
                                                             Size(1, nTo - nFrom)));
            }
        }
        rRenderContext.SetClipRegion();
    }

    // the selection, under the text
    if (m_bRect)
    {
        if (HasSelection())
        {
            Color aSelection = rStyle.GetHighlightColor();
            aSelection.Merge(rStyle.GetFieldColor(), m_bFocused ? 110 : 60);
            rRenderContext.SetFillColor(aSelection);
            const tools::Long nX = std::max(VisualX(RectLeft()), nGutter);
            const tools::Long nRight = VisualX(RectRight());
            const sal_Int32 nRectFirst = RectFirstLine();
            const sal_Int32 nRectLast = RectLastLine();
            if (nRight > nX)
                for (sal_Int32 nRow = nFirstRow; nRow <= nLastRow; ++nRow)
                {
                    const sal_Int32 nLine = m_aVisibleLines[nRow];
                    if (nLine < nRectFirst || nLine > nRectLast)
                        continue;
                    rRenderContext.DrawRect(tools::Rectangle(
                        Point(nX, nRow * m_nLineHeight - nTop), Size(nRight - nX, m_nLineHeight)));
                }
        }
    }
    else if (HasSelection())
    {
        Color aSelection = rStyle.GetHighlightColor();
        aSelection.Merge(rStyle.GetFieldColor(), m_bFocused ? 110 : 60);
        rRenderContext.SetFillColor(aSelection);
        const Range aRange = Selection();
        for (sal_Int32 nRow = nFirstRow; nRow <= nLastRow; ++nRow)
        {
            const sal_Int32 nLine = m_aVisibleLines[nRow];
            if (nLine < aRange.Start.Line || nLine > aRange.End.Line)
                continue;
            const OUString& rLine = m_aLines[nLine];
            const sal_Int32 nFrom = nLine == aRange.Start.Line ? aRange.Start.Column : 0;
            const sal_Int32 nTo = nLine == aRange.End.Line ? aRange.End.Column : rLine.getLength();
            tools::Long nX = ColumnX(rLine, nFrom);
            tools::Long nRight = ColumnX(rLine, nTo);
            if (nLine < aRange.End.Line) // the line break is selected, too
                nRight += m_nCharWidth;
            nX = std::max(nX, nGutter);
            if (nRight > nX)
                rRenderContext.DrawRect(tools::Rectangle(
                    Point(nX, nRow * m_nLineHeight - nTop), Size(nRight - nX, m_nLineHeight)));
        }
    }

    // the other places of the word under the caret, and the bracket pair
    {
        Color aMark = rStyle.GetHighlightColor();
        aMark.Merge(rStyle.GetFieldColor(), 40);
        rRenderContext.SetFillColor(aMark);
        const OUString aWord = WordAtCaret();
        if (!aWord.isEmpty() && InCode(m_aCaret))
            for (sal_Int32 nRow = nFirstRow; nRow <= nLastRow; ++nRow)
            {
                const sal_Int32 nLine = m_aVisibleLines[nRow];
                const OUString& rLine = m_aLines[nLine];
                for (sal_Int32 nAt = rLine.indexOf(aWord); nAt >= 0;
                     nAt = rLine.indexOf(aWord, nAt + aWord.getLength()))
                {
                    const sal_Int32 nEnd = nAt + aWord.getLength();
                    if ((nAt > 0 && IsWordChar(rLine[nAt - 1]))
                        || (nEnd < rLine.getLength() && IsWordChar(rLine[nEnd])))
                        continue;
                    const tools::Long nX = std::max(ColumnX(rLine, nAt), nGutter);
                    const tools::Long nRight = ColumnX(rLine, nEnd);
                    if (nRight > nX)
                        rRenderContext.DrawRect(tools::Rectangle(
                            Point(nX, nRow * m_nLineHeight - nTop), Size(nRight - nX, m_nLineHeight)));
                }
            }
        Position aBracket, aMatch;
        if (!m_bRect && !HasSelection() && FindMatchingBracket(aBracket, aMatch))
        {
            Color aPair = rStyle.GetHighlightColor();
            aPair.Merge(rStyle.GetFieldColor(), 90);
            rRenderContext.SetFillColor(aPair);
            for (const Position& rAt : { aBracket, aMatch })
            {
                const sal_Int32 nRow = RowOfLine(rAt.Line);
                if (nRow < nFirstRow || nRow > nLastRow)
                    continue;
                const OUString& rLine = m_aLines[rAt.Line];
                const tools::Long nX = ColumnX(rLine, rAt.Column);
                rRenderContext.DrawRect(tools::Rectangle(
                    Point(nX, nRow * m_nLineHeight - nTop),
                    Size(ColumnX(rLine, rAt.Column + 1) - nX, m_nLineHeight)));
            }
        }
    }

    // the text, clipped so that a scrolled line does not run under the numbers
    rRenderContext.SetClipRegion(vcl::Region(tools::Rectangle(Point(nGutter, 0), aSize)));
    for (sal_Int32 nRow = nFirstRow; nRow <= nLastRow; ++nRow)
    {
        const sal_Int32 nLine = m_aVisibleLines[nRow];
        const tools::Long nY = nRow * m_nLineHeight - nTop + 1;
        const OUString& rLine = m_aLines[nLine];

        // The line is cut into runs: the text between tokens in the plain colour,
        // each token in its own.  Positions are visual columns, so tabs line up.
        sal_Int32 nDone = 0;
        auto drawRun = [&](sal_Int32 nFrom, sal_Int32 nTo, const Color& rColor)
        {
            if (nTo <= nFrom)
                return;
            rRenderContext.SetTextColor(rColor);
            const OUString aRun = ExpandTabs(rLine.copy(0, nTo)).copy(VisualColumn(rLine, nFrom));
            rRenderContext.DrawText(
                Point(nGutter + Padding + VisualColumn(rLine, nFrom) * m_nCharWidth - nLeft, nY),
                aRun);
        };
        for (const SemanticToken& rToken : m_aTokens[nLine])
        {
            const sal_Int32 nStart = std::clamp(rToken.Start.Column, nDone, rLine.getLength());
            const sal_Int32 nEnd = std::min(nStart + rToken.Length, rLine.getLength());
            drawRun(nDone, nStart, rStyle.GetFieldTextColor());
            drawRun(nStart, nEnd, ColorOf(aPalette, rToken));
            nDone = std::max(nDone, nEnd);
        }
        drawRun(nDone, rLine.getLength(), rStyle.GetFieldTextColor());

        const FoldRange* pFold = FindFoldAtLine(nLine);
        if (pFold && pFold->bFolded)
        {
            const tools::Rectangle aEllipsis = FoldEllipsisRect(nLine);
            Color aBox = rStyle.GetHighlightColor();
            aBox.Merge(rStyle.GetFieldColor(), 35);
            rRenderContext.SetLineColor();
            rRenderContext.SetFillColor(aBox);
            rRenderContext.DrawRect(aEllipsis);
            rRenderContext.SetTextColor(rStyle.GetFieldTextColor());
            rRenderContext.DrawText(Point(aEllipsis.Left() + 2, aEllipsis.Top() + 1),
                                    u"..."_ustr);
        }
    }

    // what the analysis found wrong, underlined
    for (const Diagnostic& rDiagnostic : m_aDiagnostics)
    {
        const sal_Int32 nLine = rDiagnostic.aStart.Line;
        const sal_Int32 nRow = RowOfLine(nLine);
        if (nRow < nFirstRow || nRow > nLastRow)
            continue;
        const OUString& rLine = m_aLines[nLine];
        const sal_Int32 nFrom = std::min(rDiagnostic.aStart.Column, rLine.getLength());
        sal_Int32 nTo = nFrom;
        while (nTo < rLine.getLength() && IsWordChar(rLine[nTo]))
            ++nTo;
        if (nTo == nFrom)
            nTo = nFrom + 1; // nothing there to underline: the place itself
        const tools::Long nY = nRow * m_nLineHeight - nTop + m_nLineHeight - 3;
        const tools::Long nX1 = ColumnX(rLine, nFrom);
        const tools::Long nX2 = std::max(ColumnX(rLine, std::min(nTo, rLine.getLength())),
                                         nX1 + m_nCharWidth);
        rRenderContext.SetLineColor(rDiagnostic.eLevel >= css::code::core::Severity_ERROR
                                        ? Color(0xE5, 0x14, 0x00)
                                        : Color(0x2E, 0xA0, 0x43));
        rRenderContext.DrawWaveLine(Point(nX1, nY), Point(nX2, nY), 1, 2);
    }
    rRenderContext.SetLineColor();

    // the message of what is wrong on the caret's line, after the text
    const sal_Int32 nCaretRow = RowOfLine(m_aCaret.Line);
    if (nCaretRow >= nFirstRow && nCaretRow <= nLastRow)
        for (const Diagnostic& rDiagnostic : m_aDiagnostics)
        {
            if (rDiagnostic.aStart.Line != m_aCaret.Line)
                continue;
            const OUString& rLine = m_aLines[m_aCaret.Line];
            const OUString aMessage = rDiagnostic.aMessage.replaceAll("\n", " ");
            rRenderContext.SetTextColor(rDiagnostic.eLevel >= css::code::core::Severity_ERROR
                                            ? Color(0xE5, 0x14, 0x00)
                                            : Color(0x2E, 0xA0, 0x43));
            rRenderContext.DrawText(Point(ColumnX(rLine, rLine.getLength()) + 3 * m_nCharWidth,
                                          nCaretRow * m_nLineHeight - nTop + 1),
                                    aMessage);
            break;
        }

    // the caret; a rectangle has one on each of its lines
    if (m_bRect)
    {
        if (m_bFocused && m_bCaretOn)
        {
            rRenderContext.SetFillColor(rStyle.GetFieldTextColor());
            const sal_Int32 nRectFirst = RectFirstLine();
            const sal_Int32 nRectLast = RectLastLine();
            for (sal_Int32 nRow = nFirstRow; nRow <= nLastRow; ++nRow)
            {
                const sal_Int32 nLine = m_aVisibleLines[nRow];
                if (nLine < nRectFirst || nLine > nRectLast)
                    continue;
                rRenderContext.DrawRect(tools::Rectangle(
                    Point(VisualX(m_nCaretVisual), nRow * m_nLineHeight - nTop),
                    Size(2, m_nLineHeight)));
            }
        }
    }
    else if (m_bFocused && m_bCaretOn && nCaretRow >= nFirstRow && nCaretRow <= nLastRow)
    {
        const tools::Long nX = ColumnX(m_aLines[m_aCaret.Line], m_aCaret.Column);
        rRenderContext.SetFillColor(rStyle.GetFieldTextColor());
        rRenderContext.DrawRect(tools::Rectangle(
            Point(nX, nCaretRow * m_nLineHeight - nTop), Size(2, m_nLineHeight)));
    }
    rRenderContext.SetClipRegion();

    // the line numbers and the fold strip
    if (nGutter > 0)
    {
        const tools::Long nFoldWidth = FoldMarginWidth();
        const tools::Long nFoldX = nGutter - nFoldWidth;
        // The line-number area has the gutter's face colour; the fold strip at
        // its right stays in the field colour, continuous with the text area.
        const tools::Long nFaceWidth = nFoldWidth > 0 ? nFoldX : nGutter - 1;
        if (nFaceWidth > 0)
        {
            rRenderContext.SetFillColor(rStyle.GetFaceColor());
            rRenderContext.DrawRect(
                tools::Rectangle(Point(0, 0), Size(nFaceWidth, aSize.Height())));
        }
        const tools::Long nMarginX = 0;
        if (LineNumbers)
        {
            for (sal_Int32 nRow = nFirstRow; nRow <= nLastRow; ++nRow)
            {
                const sal_Int32 nLine = m_aVisibleLines[nRow];
                const OUString aNumber = OUString::number(nLine + 1);
                // the caret's line stands out
                rRenderContext.SetTextColor(nLine == m_aCaret.Line
                                                ? rStyle.GetFieldTextColor()
                                                : rStyle.GetDisableColor());
                rRenderContext.DrawText(
                    Point(nFoldX - Padding - aNumber.getLength() * m_nCharWidth,
                          nRow * m_nLineHeight - nTop + 1),
                    aNumber);
            }
        }
        const tools::Long nDot = std::max<tools::Long>(4, m_nLineHeight - 8);
        const AntialiasingFlags nOldAA = rRenderContext.GetAntialiasing();
        rRenderContext.SetAntialiasing(nOldAA | AntialiasingFlags::Enable);
        if (nFoldWidth > 0)
        {
            const double nCenterX = nFoldX + nFoldWidth / 2.0;
            const double nArm = FoldArm();
            const double nGap = FoldGuideGap();
            const double nTick = FoldTickLength();
            const double nBaseWidth = 1.0; // the weight of the dashed fold guides in the text
            const double nHoverWidth = std::max(nBaseWidth * 2.5, 2.2);
            const Color aFoldColor = rStyle.GetDisableColor();
            const Color aHoverColor = rStyle.GetFieldTextColor();
            const FoldRange* pHover
                = m_nHoverFoldStart >= 0 ? FindFoldAtLine(m_nHoverFoldStart) : nullptr;
            if (pHover && RowOfLine(pHover->nStart) < 0)
                pHover = nullptr;
            auto IsHiddenNested = [&](const FoldRange* pFold)
            {
                return pHover && pFold && pFold != pHover && pFold->nStart > pHover->nStart
                       && pFold->nEnd <= pHover->nEnd;
            };
            auto DrawChevron = [&](const FoldRange& rFold, sal_Int32 nRow, bool bHover)
            {
                const double nCenterY
                    = nRow * m_nLineHeight - nTop + m_nLineHeight / 2.0;
                basegfx::B2DPolygon aChevron;
                if (rFold.bFolded)
                {
                    aChevron.append(basegfx::B2DPoint(nCenterX - nArm * 0.5, nCenterY - nArm));
                    aChevron.append(basegfx::B2DPoint(nCenterX + nArm * 0.5, nCenterY));
                    aChevron.append(basegfx::B2DPoint(nCenterX - nArm * 0.5, nCenterY + nArm));
                }
                else
                {
                    aChevron.append(basegfx::B2DPoint(nCenterX - nArm, nCenterY - nArm * 0.5));
                    aChevron.append(basegfx::B2DPoint(nCenterX, nCenterY + nArm * 0.5));
                    aChevron.append(basegfx::B2DPoint(nCenterX + nArm, nCenterY - nArm * 0.5));
                }
                rRenderContext.SetFillColor();
                rRenderContext.SetLineColor(bHover ? aHoverColor : aFoldColor);
                rRenderContext.DrawPolyLine(
                    aChevron, bHover ? std::max(2.5, m_nLineHeight / 6.0)
                                     : std::max(1.0, m_nLineHeight / 10.0));
            };
            struct VisibleChevron
            {
                sal_Int32 nRow;
                const FoldRange* pFold;
            };
            std::vector<VisibleChevron> aChevrons;
            for (sal_Int32 nRow = nFirstRow; nRow <= nLastRow; ++nRow)
                if (const FoldRange* pFold = FindFoldAtLine(m_aVisibleLines[nRow]))
                    aChevrons.push_back({ nRow, pFold });
            auto DrawGuide = [&](const FoldRange& rFold, bool bHover)
            {
                const sal_Int32 nStartRow = RowOfLine(rFold.nStart);
                const sal_Int32 nEndRow = RowOfLine(rFold.nEnd);
                if (nStartRow < 0 || nEndRow < 0)
                    return;
                const double nStartY = nStartRow * m_nLineHeight - nTop + m_nLineHeight / 2.0
                                       + nArm * 0.5 + nGap;
                const double nEndY = nEndRow * m_nLineHeight - nTop + m_nLineHeight / 2.0;
                std::vector<std::pair<double, double>> aExclusions;
                for (const VisibleChevron& rChev : aChevrons)
                {
                    if (rChev.pFold == &rFold || IsHiddenNested(rChev.pFold)
                        || rChev.nRow <= nStartRow || rChev.nRow > nEndRow)
                        continue;
                    const double nChevY
                        = rChev.nRow * m_nLineHeight - nTop + m_nLineHeight / 2.0;
                    const double nHalfY = rChev.pFold->bFolded ? nArm : nArm * 0.5;
                    const double nTopY = std::max(nStartY, nChevY - nHalfY - nGap);
                    const double nBottomY = std::min(nEndY, nChevY + nHalfY + nGap);
                    if (nBottomY > nTopY)
                        aExclusions.emplace_back(nTopY, nBottomY);
                }
                std::sort(aExclusions.begin(), aExclusions.end());
                std::vector<std::pair<double, double>> aSegments;
                double nCursor = nStartY;
                for (const auto& rExcl : aExclusions)
                {
                    if (rExcl.second <= nCursor)
                        continue;
                    if (rExcl.first > nCursor)
                        aSegments.emplace_back(nCursor, rExcl.first);
                    nCursor = std::max(nCursor, rExcl.second);
                    if (nCursor >= nEndY)
                        break;
                }
                if (nCursor < nEndY)
                    aSegments.emplace_back(nCursor, nEndY);
                rRenderContext.SetFillColor();
                rRenderContext.SetLineColor(bHover ? aHoverColor : aFoldColor);
                const double nWidth = bHover ? nHoverWidth : nBaseWidth;
                bool bTickDrawn = false;
                for (const auto& rSeg : aSegments)
                {
                    basegfx::B2DPolygon aPath;
                    aPath.append(basegfx::B2DPoint(nCenterX, rSeg.first));
                    if (rSeg.second >= nEndY - 0.01)
                    {
                        aPath.append(basegfx::B2DPoint(nCenterX, nEndY));
                        aPath.append(basegfx::B2DPoint(nCenterX + nTick, nEndY));
                        bTickDrawn = true;
                    }
                    else
                        aPath.append(basegfx::B2DPoint(nCenterX, rSeg.second));
                    rRenderContext.DrawPolyLine(aPath, nWidth);
                }
                if (!bTickDrawn)
                {
                    basegfx::B2DPolygon aTick;
                    aTick.append(basegfx::B2DPoint(nCenterX, nEndY));
                    aTick.append(basegfx::B2DPoint(nCenterX + nTick, nEndY));
                    rRenderContext.DrawPolyLine(aTick, nWidth);
                }
            };
            for (const FoldRange& rFold : m_aFolds)
            {
                if (rFold.bFolded || &rFold == pHover || IsHiddenNested(&rFold))
                    continue;
                DrawGuide(rFold, false);
            }
            if (pHover && !pHover->bFolded)
                DrawGuide(*pHover, true);
            for (const VisibleChevron& rChev : aChevrons)
            {
                if (rChev.pFold == pHover || IsHiddenNested(rChev.pFold))
                    continue;
                DrawChevron(*rChev.pFold, rChev.nRow, false);
            }
            if (pHover)
            {
                const sal_Int32 nRow = RowOfLine(pHover->nStart);
                if (nRow >= nFirstRow && nRow <= nLastRow)
                    DrawChevron(*pHover, nRow, true);
            }
        }
        if (nExecRow >= nFirstRow && nExecRow <= nLastRow && MarginWidth() > 0)
        {
            // an arrow at the line the program stands at
            const tools::Long nArrowY = nExecRow * m_nLineHeight - nTop;
            const tools::Long nPad = 3;
            const tools::Long nMid = nArrowY + m_nLineHeight / 2;
            const tools::Long nShaft = (MarginWidth() - 2 * nPad) / 2;
            basegfx::B2DPolygon aArrow;
            aArrow.append(basegfx::B2DPoint(nMarginX + nPad, nMid - m_nLineHeight / 6.0));
            aArrow.append(basegfx::B2DPoint(nMarginX + nPad + nShaft, nMid - m_nLineHeight / 6.0));
            aArrow.append(basegfx::B2DPoint(nMarginX + nPad + nShaft, nArrowY + nPad));
            aArrow.append(basegfx::B2DPoint(nMarginX + MarginWidth() - nPad, nMid));
            aArrow.append(basegfx::B2DPoint(nMarginX + nPad + nShaft, nArrowY + m_nLineHeight - nPad));
            aArrow.append(basegfx::B2DPoint(nMarginX + nPad + nShaft, nMid + m_nLineHeight / 6.0));
            aArrow.append(basegfx::B2DPoint(nMarginX + nPad, nMid + m_nLineHeight / 6.0));
            aArrow.setClosed(true);
            rRenderContext.SetLineColor(Color(0x80, 0x70, 0x00));
            rRenderContext.SetFillColor(Color(0xFF, 0xDD, 0x00));
            rRenderContext.DrawPolyPolygon(basegfx::B2DPolyPolygon(aArrow));
        }
        for (const MarkedBreakpoint& rBreakpoint : m_aBreakpoints)
        {
            const sal_Int32 nRow = RowOfLine(rBreakpoint.nLine);
            if (nRow < nFirstRow || nRow > nLastRow)
                continue;
            const tools::Long nTopY = nRow * m_nLineHeight - nTop;
            const tools::Rectangle aDot(
                Point(nMarginX + (MarginWidth() - nDot) / 2, nTopY + (m_nLineHeight - nDot) / 2),
                Size(nDot, nDot));
            const Color aRed(0xE5, 0x14, 0x00);
            if (rBreakpoint.bEnabled)
            {
                rRenderContext.SetLineColor();
                rRenderContext.SetFillColor(aRed);
            }
            else
            {
                rRenderContext.SetLineColor(aRed);
                rRenderContext.SetFillColor(rStyle.GetFaceColor());
            }
            // a true circle, as bezier curves: DrawEllipse of so small a
            // rectangle comes out as a rounded square
            rRenderContext.DrawPolyPolygon(basegfx::B2DPolyPolygon(basegfx::utils::createPolygonFromCircle(
                basegfx::B2DPoint(aDot.Left() + nDot / 2.0, aDot.Top() + nDot / 2.0), nDot / 2.0)));
        }
        rRenderContext.SetAntialiasing(nOldAA);
    }

    // the proposals, over everything
    if (m_bCompActive && !m_aCompShown.empty())
    {
        constexpr size_t Rows = 10;
        const tools::Rectangle aRect = CompletionRect();
        rRenderContext.SetLineColor(rStyle.GetShadowColor());
        rRenderContext.SetFillColor(rStyle.GetFieldColor());
        rRenderContext.DrawRect(aRect);
        rRenderContext.SetClipRegion(vcl::Region(aRect));
        for (size_t nRow = 0; nRow < Rows && m_nCompTop + nRow < m_aCompShown.size(); ++nRow)
        {
            const size_t nIndex = m_nCompTop + nRow;
            const auto& rItem = m_aCompAll[m_aCompShown[nIndex]];
            const tools::Long nRowY = aRect.Top() + 1 + nRow * m_nLineHeight;
            const bool bSelected = nIndex == m_nCompSelected;
            if (bSelected)
            {
                rRenderContext.SetLineColor();
                rRenderContext.SetFillColor(rStyle.GetHighlightColor());
                rRenderContext.DrawRect(tools::Rectangle(Point(aRect.Left() + 1, nRowY),
                                                         Size(aRect.GetWidth() - 2, m_nLineHeight)));
            }
            rRenderContext.SetTextColor(bSelected ? rStyle.GetHighlightTextColor()
                                                  : rStyle.GetFieldTextColor());
            rRenderContext.DrawText(Point(aRect.Left() + Padding, nRowY + 1), rItem.Label);
            if (!rItem.Detail.isEmpty())
            {
                const tools::Long nDetailX
                    = aRect.Right() - Padding - rItem.Detail.getLength() * m_nCharWidth;
                if (nDetailX > aRect.Left() + Padding + (rItem.Label.getLength() + 1) * m_nCharWidth)
                {
                    rRenderContext.SetTextColor(bSelected ? rStyle.GetHighlightTextColor()
                                                          : rStyle.GetDisableColor());
                    rRenderContext.DrawText(Point(nDetailX, nRowY + 1), rItem.Detail);
                }
            }
        }
        rRenderContext.SetClipRegion();
    }

    // the parameters of the call, over everything
    if (m_bSigActive && !m_aSignatures.empty()
        && m_aSigParen.Line < static_cast<sal_Int32>(m_aLines.size()))
    {
        const size_t nShown = SignatureShown();
        const css::code::complete::Signature& rSignature = m_aSignatures[nShown];
        const tools::Rectangle aRect = SignatureRect();
        rRenderContext.SetLineColor(rStyle.GetShadowColor());
        rRenderContext.SetFillColor(rStyle.GetFieldColor());
        rRenderContext.DrawRect(aRect);
        rRenderContext.SetClipRegion(vcl::Region(aRect));
        OUString aCounter;
        if (m_aSignatures.size() > 1)
            aCounter = OUString::number(nShown + 1) + "/" + OUString::number(m_aSignatures.size())
                       + " ";
        sal_Int32 nFrom = 0, nTo = 0;
        if (m_nSigParameter < rSignature.Parameters.getLength())
        {
            nFrom = rSignature.Parameters[m_nSigParameter].Start;
            nTo = rSignature.Parameters[m_nSigParameter].End;
        }
        const OUString& rLabel = rSignature.Label;
        nFrom = std::clamp<sal_Int32>(nFrom, 0, rLabel.getLength());
        nTo = std::clamp<sal_Int32>(nTo, nFrom, rLabel.getLength());
        const OUString aBefore = aCounter + rLabel.copy(0, nFrom);
        const vcl::Font aOldFont = rRenderContext.GetFont();
        vcl::Font aBold = aOldFont;
        aBold.SetWeight(WEIGHT_BOLD);
        tools::Long nX = aRect.Left() + Padding;
        const tools::Long nY = aRect.Top() + 1;
        rRenderContext.SetTextColor(rStyle.GetFieldTextColor());
        rRenderContext.DrawText(Point(nX, nY), aBefore);
        nX += rRenderContext.GetTextWidth(aBefore);
        rRenderContext.SetFont(aBold);
        rRenderContext.SetTextColor(rStyle.GetActiveColor().IsDark() ? Color(0x4F, 0xC1, 0xFF)
                                                                     : Color(0x00, 0x5A, 0xB5));
        const OUString aCurrent = rLabel.copy(nFrom, nTo - nFrom);
        rRenderContext.DrawText(Point(nX, nY), aCurrent);
        nX += rRenderContext.GetTextWidth(aCurrent);
        rRenderContext.SetFont(aOldFont);
        rRenderContext.SetTextColor(rStyle.GetFieldTextColor());
        rRenderContext.DrawText(Point(nX, nY), rLabel.copy(nTo));
        if (!rSignature.Documentation.isEmpty())
        {
            rRenderContext.SetTextColor(rStyle.GetDisableColor());
            rRenderContext.DrawText(Point(aRect.Left() + Padding, nY + m_nLineHeight),
                                    rSignature.Documentation.replaceAll("\n", " "));
        }
        rRenderContext.SetClipRegion();
    }
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
