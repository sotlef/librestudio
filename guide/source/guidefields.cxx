/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guidefields.hxx"

#include <rtl/strbuf.hxx>
#include <rtl/ustrbuf.hxx>

#include <algorithm>

namespace guide
{
namespace
{
constexpr char AnchorPrefix[] = "anchor:";
constexpr char ImagePrefix[] = "image:";

bool IsUnreserved(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
           || c == '-' || c == '_' || c == '.' || c == '~';
}

int HexValue(sal_Unicode c)
{
    if (c >= u'0' && c <= u'9')
        return c - u'0';
    if (c >= u'a' && c <= u'f')
        return c - u'a' + 10;
    if (c >= u'A' && c <= u'F')
        return c - u'A' + 10;
    return -1;
}
}

OUString PercentEncode(const OUString& rText)
{
    const OString aBytes = OUStringToOString(rText, RTL_TEXTENCODING_UTF8);
    static const char aHex[] = "0123456789ABCDEF";
    OStringBuffer aOut;
    for (sal_Int32 i = 0; i < aBytes.getLength(); ++i)
    {
        const unsigned char c = static_cast<unsigned char>(aBytes[i]);
        if (IsUnreserved(c))
            aOut.append(static_cast<char>(c));
        else
        {
            aOut.append('%');
            aOut.append(aHex[c >> 4]);
            aOut.append(aHex[c & 0x0f]);
        }
    }
    return OStringToOUString(aOut.makeStringAndClear(), RTL_TEXTENCODING_UTF8);
}

OUString PercentDecode(const OUString& rText)
{
    const OString aBytes = OUStringToOString(rText, RTL_TEXTENCODING_UTF8);
    OStringBuffer aOut;
    for (sal_Int32 i = 0; i < aBytes.getLength(); ++i)
    {
        if (aBytes[i] == '%' && i + 2 < aBytes.getLength())
        {
            const int nHigh = HexValue(static_cast<unsigned char>(aBytes[i + 1]));
            const int nLow = HexValue(static_cast<unsigned char>(aBytes[i + 2]));
            if (nHigh >= 0 && nLow >= 0)
            {
                aOut.append(static_cast<char>((nHigh << 4) | nLow));
                i += 2;
                continue;
            }
        }
        aOut.append(aBytes[i]);
    }
    return OStringToOUString(aOut.makeStringAndClear(), RTL_TEXTENCODING_UTF8);
}

OUString EncodeAnchorUrl(const OUString& rName)
{
    return OUString::createFromAscii(AnchorPrefix) + PercentEncode(rName);
}

bool IsAnchorUrl(const OUString& rUrl)
{
    return rUrl.startsWith(OUString::createFromAscii(AnchorPrefix));
}

bool DecodeAnchorUrl(const OUString& rUrl, OUString& rName)
{
    if (!IsAnchorUrl(rUrl))
        return false;
    rName = PercentDecode(rUrl.copy(sizeof(AnchorPrefix) - 1));
    return !rName.isEmpty();
}

OUString EncodeImageUrl(const ImageRef& rImage)
{
    OUString aUrl = OUString::createFromAscii(ImagePrefix) + PercentEncode(rImage.aPath);
    bool bQuery = false;
    if (rImage.nWidthPx > 0)
    {
        aUrl += u"?width="_ustr + OUString::number(rImage.nWidthPx);
        bQuery = true;
    }
    if (!rImage.aCaption.isEmpty())
    {
        aUrl += bQuery ? u"&caption="_ustr : u"?caption="_ustr;
        aUrl += PercentEncode(rImage.aCaption);
        bQuery = true;
    }
    return aUrl;
}

bool IsImageUrl(const OUString& rUrl)
{
    return rUrl.startsWith(OUString::createFromAscii(ImagePrefix));
}

bool DecodeImageUrl(const OUString& rUrl, ImageRef& rImage)
{
    if (!IsImageUrl(rUrl))
        return false;
    rImage = ImageRef();
    const OUString aRest = rUrl.copy(sizeof(ImagePrefix) - 1);
    const sal_Int32 nQuery = aRest.indexOf(u'?');
    const OUString aPath = nQuery >= 0 ? aRest.copy(0, nQuery) : aRest;
    rImage.aPath = PercentDecode(aPath);
    if (nQuery < 0)
        return !rImage.aPath.isEmpty();
    const OUString aQuery = aRest.copy(nQuery + 1);
    sal_Int32 nPos = 0;
    while (nPos <= aQuery.getLength())
    {
        const sal_Int32 nAmp = aQuery.indexOf(u'&', nPos);
        const OUString aPart = nAmp >= 0 ? aQuery.copy(nPos, nAmp - nPos)
                                         : aQuery.copy(nPos);
        const sal_Int32 nEq = aPart.indexOf(u'=');
        const OUString aKey = nEq >= 0 ? aPart.copy(0, nEq) : aPart;
        const OUString aValue = nEq >= 0 ? aPart.copy(nEq + 1) : OUString();
        if (aKey == u"width")
            rImage.nWidthPx = std::max<sal_Int32>(0, aValue.toInt32());
        else if (aKey == u"caption")
            rImage.aCaption = PercentDecode(aValue);
        if (nAmp < 0)
            break;
        nPos = nAmp + 1;
    }
    return !rImage.aPath.isEmpty();
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
