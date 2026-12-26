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
#include <tools/color.hxx>

namespace guide
{
enum class ParagraphStyle
{
    Normal,
    Heading1,
    Heading2,
    Heading3,
    Quote,
    Code
};

enum class ListKind
{
    None,
    Bullet,
    Numbered
};

struct CharacterFormat
{
    OUString sFontFamily;
    sal_Int32 nFontSizePt = 12;
    bool bBold = false;
    bool bItalic = false;
    bool bUnderline = false;
    bool bStrikeout = false;
    int nEscapement = 0;
    Color nTextColor = COL_AUTO;
    Color nBackgroundColor = COL_AUTO;
};

struct ParagraphFormat
{
    int nAlign = 0;
    int nLeftIndentPt = 0;
    int nRightIndentPt = 0;
    int nFirstLineIndentPt = 0;
    int nSpaceAbovePt = 0;
    int nSpaceBelowPt = 0;
    int nLineSpacingPct = 100;
};

struct FindOptions
{
    bool bMatchCase = false;
    bool bWholeWords = false;
};

struct FindDialogState
{
    OUString aFindWhat;
    OUString aReplaceWith;
    bool bMatchCase = false;
    bool bWholeWords = false;
};

OUString HorizontalRuleText();
bool IsHorizontalRuleText(const OUString& rText);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
