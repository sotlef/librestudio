/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include <rtl/textenc.h>
#include <rtl/ustring.hxx>

#include <vector>

namespace codeservices
{
/// How the bytes of a text file are turned into text and back.
enum class TextEncodingKind
{
    /// one byte per character, through rtl's codec for eEncoding
    Byte,
    /// two bytes per character.  rtl only converts in the machine's own order
    /// (RTL_TEXTENCODING_UNICODE) and a file says which order it is in, so the
    /// two of them are converted here rather than asked of rtl
    Utf16LittleEndian,
    Utf16BigEndian,
    /// whatever the locale the process runs in writes by default: the "ANSI" row of
    /// this table, which is a slot rather than an encoding and means a different
    /// thing on every machine by design
    System
};

/// One entry of the list an encoding menu shows and a session remembers.  The
/// list, not a rtl_TextEncoding, is what an editor needs: the user reads names,
/// a file has to say which one it was written as, and a menu has to put the two
/// next to each other.
struct TextEncodingInfo
{
    /// as XTextDocument::Encoding spells it, and as session.json stores it
    OUString aName;
    /// what the menu item says ("Cyrillic (KOI8-R)")
    OUString aLabel;
    /// what the menu separates the list by ("Unicode", "Cyrillic", ...)
    OUString aGroup;
    /// the codec, for Byte and System
    rtl_TextEncoding eEncoding = RTL_TEXTENCODING_DONTKNOW;
    TextEncodingKind eKind = TextEncodingKind::Byte;
    /// whether saving this encoding puts a byte-order mark in front, so that a
    /// file that had one does not lose it by being saved
    bool bWriteByteOrderMark = false;
};

/// The encodings worth offering, in menu order.
const std::vector<TextEncodingInfo>& TextEncodings();
std::vector<OUString> TextEncodingNames();

/// The entry that name asks for; UTF-8 for a name nothing recognises, which is
/// what a file that never said anything about itself is.
const TextEncodingInfo& TextEncodingOfName(const OUString& rName);
bool IsTextEncodingName(const OUString& rName);

/// What a file's bytes are: a byte-order mark first, since a file that says what
/// it is should be believed; then UTF-8, if the bytes really are UTF-8; then
/// whatever ICU's detector makes of them; then the system's own encoding, which
/// is what an editor that has to show something falls back to.
const TextEncodingInfo& DetectTextEncoding(const OString& rBytes);

/// Text from bytes.  False when the bytes are not that encoding, with what could
/// be read anyway -- an editor shows the text and marks the encoding wrong, it
/// does not refuse to draw the file.
bool DecodeBytes(const OString& rBytes, const TextEncodingInfo& rInfo, OUString& rText);
/// The bytes of text, with the byte-order mark the encoding calls for.
OString EncodeText(const OUString& rText, const TextEncodingInfo& rInfo);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
