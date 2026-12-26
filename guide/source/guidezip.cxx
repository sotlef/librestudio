/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guidezip.hxx"

#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>

namespace guide
{
namespace
{
constexpr uint32_t LocalHeaderSignature = 0x04034b50;
constexpr uint32_t CentralHeaderSignature = 0x02014b50;
constexpr uint32_t EndOfCentralDirSignature = 0x06054b50;
constexpr std::size_t MaxEntrySize = 512u * 1024u * 1024u;

uint16_t ReadU16(const unsigned char* p)
{
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t ReadU32(const unsigned char* p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8)
           | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

void AppendU16(std::string& rOut, uint16_t nValue)
{
    rOut.push_back(static_cast<char>(nValue & 0xff));
    rOut.push_back(static_cast<char>((nValue >> 8) & 0xff));
}

void AppendU32(std::string& rOut, uint32_t nValue)
{
    rOut.push_back(static_cast<char>(nValue & 0xff));
    rOut.push_back(static_cast<char>((nValue >> 8) & 0xff));
    rOut.push_back(static_cast<char>((nValue >> 16) & 0xff));
    rOut.push_back(static_cast<char>((nValue >> 24) & 0xff));
}

bool SafeEntryName(const OString& rName)
{
    if (rName.isEmpty() || rName[0] == '/')
        return false;
    const sal_Int32 nLen = rName.getLength();
    for (sal_Int32 i = 0; i < nLen; ++i)
    {
        const char c = rName[i];
        if (c == '\\')
            return false;
        if (c == '.' && i + 1 < nLen && rName[i + 1] == '.')
            if (i == 0 || rName[i - 1] == '/')
                return false;
    }
    return true;
}

bool InflateEntry(const unsigned char* pSrc, std::size_t nSrcLen, std::size_t nDstLen,
                  OString& rOut)
{
    if (nDstLen > MaxEntrySize)
        return false;
    std::string aOut(nDstLen, '\0');
    if (nDstLen == 0)
    {
        rOut = OString();
        return true;
    }
    z_stream aStream{};
    if (inflateInit2(&aStream, -MAX_WBITS) != Z_OK)
        return false;
    aStream.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(pSrc));
    aStream.avail_in = static_cast<uInt>(nSrcLen);
    aStream.next_out = reinterpret_cast<Bytef*>(aOut.data());
    aStream.avail_out = static_cast<uInt>(nDstLen);
    int nResult = inflate(&aStream, Z_FINISH);
    inflateEnd(&aStream);
    if (nResult != Z_STREAM_END || aStream.total_out != nDstLen)
        return false;
    rOut = OString(aOut.data(), static_cast<sal_Int32>(aOut.size()));
    return true;
}

bool DeflateEntry(const char* pSrc, std::size_t nSrcLen, std::string& rOut)
{
    z_stream aStream{};
    if (deflateInit2(&aStream, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8,
                     Z_DEFAULT_STRATEGY)
        != Z_OK)
        return false;
    const uLong uBound = deflateBound(&aStream, nSrcLen);
    rOut.resize(uBound);
    aStream.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(pSrc));
    aStream.avail_in = static_cast<uInt>(nSrcLen);
    aStream.next_out = reinterpret_cast<Bytef*>(rOut.data());
    aStream.avail_out = static_cast<uInt>(rOut.size());
    const int nResult = deflate(&aStream, Z_FINISH);
    const uLong nProduced = aStream.total_out;
    deflateEnd(&aStream);
    if (nResult != Z_STREAM_END)
        return false;
    rOut.resize(nProduced);
    return true;
}
}

bool ReadZip(const OString& rBytes, std::vector<ZipEntry>& rEntries, OUString& rError)
{
    rEntries.clear();
    const std::size_t nSize = rBytes.getLength();
    if (nSize < 22)
    {
        rError = u"The project file is damaged"_ustr;
        return false;
    }
    const auto* pData = reinterpret_cast<const unsigned char*>(rBytes.getStr());
    const std::size_t nSearch = std::min<std::size_t>(nSize, 22 + 65535);
    std::size_t nEocd = nSize;
    for (std::size_t i = nSize - 22;; --i)
    {
        if (ReadU32(pData + i) == EndOfCentralDirSignature)
        {
            nEocd = i;
            break;
        }
        if (i == 0 || nSize - i >= nSearch)
            break;
    }
    if (nEocd == nSize)
    {
        rError = u"Not a LibreStudio Guide project"_ustr;
        return false;
    }
    const uint16_t nDisk = ReadU16(pData + nEocd + 4);
    const uint16_t nCdDisk = ReadU16(pData + nEocd + 6);
    const uint16_t nCount = ReadU16(pData + nEocd + 10);
    const uint32_t nCdSize = ReadU32(pData + nEocd + 12);
    const uint32_t nCdOffset = ReadU32(pData + nEocd + 16);
    if (nDisk != 0 || nCdDisk != 0 || nCdOffset > nSize || nCdSize > nSize - nCdOffset)
    {
        rError = u"The project file is damaged"_ustr;
        return false;
    }
    std::size_t nPos = nCdOffset;
    const std::size_t nCdEnd = nCdOffset + nCdSize;
    for (uint16_t i = 0; i < nCount; ++i)
    {
        if (nPos + 46 > nCdEnd || ReadU32(pData + nPos) != CentralHeaderSignature)
        {
            rError = u"The project file is damaged"_ustr;
            return false;
        }
        const uint16_t nFlags = ReadU16(pData + nPos + 8);
        const uint16_t nMethod = ReadU16(pData + nPos + 10);
        const uint32_t nCrc = ReadU32(pData + nPos + 16);
        const uint32_t nCompSize = ReadU32(pData + nPos + 20);
        const uint32_t nUncompSize = ReadU32(pData + nPos + 24);
        const uint16_t nNameLen = ReadU16(pData + nPos + 28);
        const uint16_t nExtraLen = ReadU16(pData + nPos + 30);
        const uint16_t nCommentLen = ReadU16(pData + nPos + 32);
        const uint32_t nLocalOffset = ReadU32(pData + nPos + 42);
        if (nPos + 46 + nNameLen + nExtraLen + nCommentLen > nCdEnd)
        {
            rError = u"The project file is damaged"_ustr;
            return false;
        }
        const OString aName(reinterpret_cast<const char*>(pData + nPos + 46), nNameLen);
        nPos += 46 + nNameLen + nExtraLen + nCommentLen;
        if (!aName.endsWith("/"))
        {
            if (nFlags & 0x0001)
            {
                rError = u"The project file is damaged"_ustr;
                return false;
            }
            if (!SafeEntryName(aName) || (nMethod != 0 && nMethod != 8)
                || nUncompSize > MaxEntrySize)
            {
                rError = u"The project file is damaged"_ustr;
                return false;
            }
            if (static_cast<std::size_t>(nLocalOffset) + 30 > nSize
                || ReadU32(pData + nLocalOffset) != LocalHeaderSignature)
            {
                rError = u"The project file is damaged"_ustr;
                return false;
            }
            const uint16_t nLocalName = ReadU16(pData + nLocalOffset + 26);
            const uint16_t nLocalExtra = ReadU16(pData + nLocalOffset + 28);
            const std::size_t nDataPos
                = static_cast<std::size_t>(nLocalOffset) + 30 + nLocalName + nLocalExtra;
            if (nDataPos > nSize || nCompSize > nSize - nDataPos)
            {
                rError = u"The project file is damaged"_ustr;
                return false;
            }
            ZipEntry aEntry;
            aEntry.aName = aName;
            if (nMethod == 0)
            {
                if (nCompSize != nUncompSize)
                {
                    rError = u"The project file is damaged"_ustr;
                    return false;
                }
                aEntry.aData = OString(reinterpret_cast<const char*>(pData + nDataPos),
                                       static_cast<sal_Int32>(nCompSize));
            }
            else if (!InflateEntry(pData + nDataPos, nCompSize, nUncompSize, aEntry.aData))
            {
                rError = u"The project file is damaged"_ustr;
                return false;
            }
            const uLong nActualCrc = crc32(
                0, reinterpret_cast<const Bytef*>(aEntry.aData.getStr()),
                static_cast<uInt>(aEntry.aData.getLength()));
            if (static_cast<uint32_t>(nActualCrc) != nCrc)
            {
                rError = u"The project file is damaged"_ustr;
                return false;
            }
            rEntries.push_back(std::move(aEntry));
        }
    }
    return true;
}

bool WriteZip(const std::vector<ZipEntry>& rEntries, OString& rOut, OUString& rError)
{
    if (rEntries.size() > std::numeric_limits<uint16_t>::max())
    {
        rError = u"Cannot write the project file"_ustr;
        return false;
    }
    struct CentralEntry
    {
        std::string aName;
        uint16_t nFlags;
        uint16_t nMethod;
        uint32_t nCrc;
        uint32_t nCompSize;
        uint32_t nUncompSize;
        uint32_t nLocalOffset;
    };
    std::string aOut;
    std::vector<CentralEntry> aCentral;
    aCentral.reserve(rEntries.size());
    for (const ZipEntry& rEntry : rEntries)
    {
        if (rEntry.aName.isEmpty() || rEntry.aName.getLength() > 65535
            || static_cast<sal_uInt64>(rEntry.aData.getLength()) > 0xFFFFFFFFu)
        {
            rError = u"Cannot write the project file"_ustr;
            return false;
        }
        const std::size_t nRawSize = static_cast<std::size_t>(rEntry.aData.getLength());
        const uint32_t nCrc = static_cast<uint32_t>(
            crc32(0, reinterpret_cast<const Bytef*>(rEntry.aData.getStr()),
                  static_cast<uInt>(nRawSize)));
        std::string aCompressed;
        bool bCompressed = false;
        if (!rEntry.bStore && nRawSize > 0
            && DeflateEntry(rEntry.aData.getStr(), nRawSize, aCompressed)
            && aCompressed.size() < nRawSize)
            bCompressed = true;
        std::string aStored;
        if (!bCompressed && nRawSize > 0)
            aStored.assign(rEntry.aData.getStr(), nRawSize);
        const std::string& rPayload = bCompressed ? aCompressed : aStored;
        if (aOut.size() > std::numeric_limits<uint32_t>::max()
            || rPayload.size() > std::numeric_limits<uint32_t>::max())
        {
            rError = u"Cannot write the project file"_ustr;
            return false;
        }
        CentralEntry aInfo;
        aInfo.aName = std::string(rEntry.aName.getStr(), rEntry.aName.getLength());
        aInfo.nFlags = 0x0800;
        aInfo.nMethod = bCompressed ? 8 : 0;
        aInfo.nCrc = nCrc;
        aInfo.nCompSize = static_cast<uint32_t>(rPayload.size());
        aInfo.nUncompSize = static_cast<uint32_t>(nRawSize);
        aInfo.nLocalOffset = static_cast<uint32_t>(aOut.size());

        AppendU32(aOut, LocalHeaderSignature);
        AppendU16(aOut, 20);
        AppendU16(aOut, aInfo.nFlags);
        AppendU16(aOut, aInfo.nMethod);
        AppendU16(aOut, 0);
        AppendU16(aOut, 0x0021);
        AppendU32(aOut, aInfo.nCrc);
        AppendU32(aOut, aInfo.nCompSize);
        AppendU32(aOut, aInfo.nUncompSize);
        AppendU16(aOut, static_cast<uint16_t>(aInfo.aName.size()));
        AppendU16(aOut, 0);
        aOut += aInfo.aName;
        aOut += rPayload;
        aCentral.push_back(std::move(aInfo));
    }
    if (aOut.size() > std::numeric_limits<uint32_t>::max())
    {
        rError = u"Cannot write the project file"_ustr;
        return false;
    }
    const uint32_t nCdOffset = static_cast<uint32_t>(aOut.size());
    for (const CentralEntry& rEntry : aCentral)
    {
        AppendU32(aOut, CentralHeaderSignature);
        AppendU16(aOut, 20);
        AppendU16(aOut, 20);
        AppendU16(aOut, rEntry.nFlags);
        AppendU16(aOut, rEntry.nMethod);
        AppendU16(aOut, 0);
        AppendU16(aOut, 0x0021);
        AppendU32(aOut, rEntry.nCrc);
        AppendU32(aOut, rEntry.nCompSize);
        AppendU32(aOut, rEntry.nUncompSize);
        AppendU16(aOut, static_cast<uint16_t>(rEntry.aName.size()));
        AppendU16(aOut, 0);
        AppendU16(aOut, 0);
        AppendU16(aOut, 0);
        AppendU16(aOut, 0);
        AppendU32(aOut, 0);
        AppendU32(aOut, rEntry.nLocalOffset);
        aOut += rEntry.aName;
    }
    if (aOut.size() > std::numeric_limits<uint32_t>::max()
        || aOut.size() - nCdOffset > std::numeric_limits<uint32_t>::max())
    {
        rError = u"Cannot write the project file"_ustr;
        return false;
    }
    const uint32_t nCdSize = static_cast<uint32_t>(aOut.size()) - nCdOffset;
    AppendU32(aOut, EndOfCentralDirSignature);
    AppendU16(aOut, 0);
    AppendU16(aOut, 0);
    AppendU16(aOut, static_cast<uint16_t>(aCentral.size()));
    AppendU16(aOut, static_cast<uint16_t>(aCentral.size()));
    AppendU32(aOut, nCdSize);
    AppendU32(aOut, nCdOffset);
    AppendU16(aOut, 0);
    rOut = OString(aOut.data(), static_cast<sal_Int32>(aOut.size()));
    return true;
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
