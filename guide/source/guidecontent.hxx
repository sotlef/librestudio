/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "guidetypes.hxx"

#include <com/sun/star/guide/GuideBlock.hpp>

#include <functional>
#include <utility>
#include <vector>

namespace guide::content
{
struct CharState
{
    bool bBold = false;
    bool bItalic = false;
    bool bUnderline = false;
    bool bStrike = false;
    int nEscapement = 0;
    OUString sFontFamily;
    sal_Int32 nFontSizePt = 12;
    Color aTextColor = COL_AUTO;
    Color aBackgroundColor = COL_AUTO;

    bool operator==(const CharState& rOther) const
    {
        return bBold == rOther.bBold && bItalic == rOther.bItalic
               && bUnderline == rOther.bUnderline && bStrike == rOther.bStrike
               && nEscapement == rOther.nEscapement && sFontFamily == rOther.sFontFamily
               && nFontSizePt == rOther.nFontSizePt && aTextColor == rOther.aTextColor
               && aBackgroundColor == rOther.aBackgroundColor;
    }
};

struct ParsedRun
{
    enum class Kind
    {
        Text,
        Link,
        Anchor,
        Image
    };
    Kind eKind = Kind::Text;
    OUString aText;
    OUString aTarget;
    OUString aCaption;
    sal_Int32 nWidthPx = 0;
    CharState aState;
};

struct ParsedPara
{
    ParagraphStyle eStyle = ParagraphStyle::Normal;
    ListKind eList = ListKind::None;
    sal_Int16 nLevel = 0;
    ParagraphFormat aFormat;
    OUString aRaw;
    std::vector<ParsedRun> aRuns;
    bool bHorizontalRule = false;
    bool bFromFence = false;
    OUString aFenceInfo;
};

ParagraphFormat DefaultParagraphFormat(ParagraphStyle eStyle);
CharState DefaultCharState(const OUString& rDefaultFontFamily, ParagraphStyle eStyle);
OUString EscapeHtmlAttr(const OUString& rText);
OUString ColorToHex(const Color& rColor);
OUString EscapeMarkdownText(const OUString& rText);
OUString EscapeLinkDestination(const OUString& rUrl);
OUString EscapeBlockLineStart(OUString rLine);
bool IsDefaultParagraphFormat(const ParagraphFormat& rFormat, ParagraphStyle eStyle);
OUString DirectiveToString(const std::vector<std::pair<OUString, OUString>>& rAttrs,
                           bool bEmpty);
OUString FormatSpanStyle(const CharState& rActual, const CharState& rDefault);
OUString WrapFormatted(const OUString& rText, const CharState& rActual, const CharState& rDefault);

std::vector<ParsedPara> ParseMarkdown(const OUString& rMarkdown,
                                      const OUString& rDefaultFontFamily = OUString());
OUString SerializeMarkdown(const std::vector<ParsedPara>& rParas,
                           const OUString& rDefaultFontFamily = OUString());
OUString RenderHtml(const std::vector<ParsedPara>& rParas,
                    const std::function<OUString(const OUString&)>& rResolver = {});
std::vector<com::sun::star::guide::GuideBlock>
    ToBlocks(const std::vector<ParsedPara>& rParas);
std::vector<ParsedPara>
    FromBlocks(const std::vector<com::sun::star::guide::GuideBlock>& rBlocks);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
