/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideproject.hxx"

#include <osl/detail/file.h>
#include <osl/file.hxx>
#include <rtl/strbuf.hxx>
#include <rtl/uri.hxx>
#include <sal/log.hxx>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <algorithm>
#include <set>
#include <sstream>

namespace guide
{
namespace
{
namespace pt = boost::property_tree;

constexpr char ProjectFormat[] = "librestudio-guide-project";
constexpr char FormatVersion[] = "2";

OUString EncodeParagraphMeta(const ParagraphMeta& rMeta)
{
    const char* pStyle = "normal";
    switch (rMeta.eStyle)
    {
        case ParagraphStyle::Heading1:
            pStyle = "h1";
            break;
        case ParagraphStyle::Heading2:
            pStyle = "h2";
            break;
        case ParagraphStyle::Heading3:
            pStyle = "h3";
            break;
        case ParagraphStyle::Quote:
            pStyle = "quote";
            break;
        case ParagraphStyle::Code:
            pStyle = "code";
            break;
        case ParagraphStyle::Normal:
            break;
    }
    OUString aText = OUString::createFromAscii(pStyle);
    if (rMeta.eList == ListKind::Bullet)
        aText += u"+bullet"_ustr;
    else if (rMeta.eList == ListKind::Numbered)
        aText += u"+numbered"_ustr;
    if (rMeta.eList != ListKind::None && rMeta.nListLevel > 0)
        aText += u":"_ustr + OUString::number(rMeta.nListLevel);
    return aText;
}

ParagraphMeta DecodeParagraphMeta(const OUString& rText)
{
    ParagraphMeta aMeta;
    OUString aStyle = rText;
    OUString aList;
    const sal_Int32 nPlus = rText.indexOf(u'+');
    if (nPlus >= 0)
    {
        aStyle = rText.copy(0, nPlus);
        aList = rText.copy(nPlus + 1);
    }
    if (aStyle == u"h1" || aStyle == u"heading1")
        aMeta.eStyle = ParagraphStyle::Heading1;
    else if (aStyle == u"h2" || aStyle == u"heading2")
        aMeta.eStyle = ParagraphStyle::Heading2;
    else if (aStyle == u"h3" || aStyle == u"heading3")
        aMeta.eStyle = ParagraphStyle::Heading3;
    else if (aStyle == u"quote")
        aMeta.eStyle = ParagraphStyle::Quote;
    else if (aStyle == u"code")
        aMeta.eStyle = ParagraphStyle::Code;

    if (aList.startsWith(u"bullet") || aList.startsWith(u"numbered"))
    {
        aMeta.eList = aList.startsWith(u"bullet") ? ListKind::Bullet : ListKind::Numbered;
        const sal_Int32 nColon = aList.indexOf(u':');
        if (nColon >= 0)
        {
            const sal_Int32 nLevel = aList.copy(nColon + 1).toInt32();
            aMeta.nListLevel = static_cast<sal_Int16>(std::clamp<sal_Int32>(nLevel, 0, 8));
        }
    }
    return aMeta;
}

std::string Utf8(const OUString& rText)
{
    return OUStringToOString(rText, RTL_TEXTENCODING_UTF8).getStr();
}

OUString GetText(const pt::ptree& rTree, const char* pKey, const OUString& rDefault)
{
    if (auto aValue = rTree.get_optional<std::string>(pKey))
        return OUString::fromUtf8(*aValue);
    return rDefault;
}

bool ReadFile(const OUString& rUrl, OString& rBytes)
{
    osl::File aFile(rUrl);
    if (aFile.open(osl_File_OpenFlag_Read) != osl::FileBase::E_None)
        return false;
    OStringBuffer aBuf;
    char aData[16384];
    sal_uInt64 nRead = 0;
    osl::FileBase::RC eRC;
    while ((eRC = aFile.read(aData, sizeof aData, nRead)) == osl::FileBase::E_None && nRead)
        aBuf.append(aData, static_cast<sal_Int32>(nRead));
    aFile.close();
    if (eRC != osl::FileBase::E_None)
        return false;
    rBytes = aBuf.makeStringAndClear();
    return true;
}

bool WriteFile(const OUString& rUrl, const OString& rBytes)
{
    const sal_Int32 nSlash = rUrl.lastIndexOf('/');
    if (nSlash > 0)
        osl::Directory::createPath(rUrl.copy(0, nSlash));
    osl::File aFile(rUrl);
    if (aFile.open(osl_File_OpenFlag_Write | osl_File_OpenFlag_Create | osl_File_OpenFlag_NoExcl
                   | osl_File_OpenFlag_Trunc)
        != osl::FileBase::E_None)
        return false;
    sal_uInt64 nWritten = 0;
    const osl::FileBase::RC eRC = aFile.write(rBytes.getStr(), rBytes.getLength(), nWritten);
    aFile.close();
    return eRC == osl::FileBase::E_None
           && nWritten == static_cast<sal_uInt64>(rBytes.getLength());
}

sal_Int32 IdNumber(const OUString& rId)
{
    const sal_Int32 nDash = rId.lastIndexOf('-');
    if (nDash < 0)
        return 0;
    const OUString aTail = rId.copy(nDash + 1);
    if (aTail.isEmpty())
        return 0;
    for (sal_Int32 i = 0; i < aTail.getLength(); ++i)
        if (aTail[i] < u'0' || aTail[i] > u'9')
            return 0;
    return aTail.toInt32();
}
}

GuideProject::GuideProject() { Reset(); }

void GuideProject::Reset()
{
    maTopics.clear();
    msUrl.clear();
    mbModified = false;
    mnNextId = 2;
    GuideTopic aFirst;
    aFirst.aId = u"topic-1"_ustr;
    aFirst.aTitle = u"Introduction"_ustr;
    maTopics.push_back(std::move(aFirst));
}

bool GuideProject::Load(const OUString& rUrl, OUString& rError)
{
    OString aBytes;
    if (!ReadFile(rUrl, aBytes))
    {
        rError = u"Cannot read the project file"_ustr;
        return false;
    }
    try
    {
        pt::ptree aTree;
        std::istringstream aStream(aBytes.getStr());
        pt::read_json(aStream, aTree);
        if (aTree.get<std::string>("format", "") != ProjectFormat)
        {
            rError = u"Not a LibreStudio Guide project"_ustr;
            return false;
        }
        std::vector<GuideTopic> aTopics;
        std::set<OUString> aIds;
        sal_Int32 nGeneratedId = 0;
        if (auto aList = aTree.get_child_optional("topics"))
            for (const auto& rEntry : *aList)
            {
                const pt::ptree& rNode = rEntry.second;
                GuideTopic aTopic;
                aTopic.aId = GetText(rNode, "id", OUString());
                aTopic.aTitle = GetText(rNode, "title", OUString());
                aTopic.aParent = GetText(rNode, "parent", OUString());
                aTopic.aContent = GetText(rNode, "content", OUString());
                if (auto aParagraphs = rNode.get_child_optional("paragraphs"))
                    for (const auto& rParagraph : *aParagraphs)
                        aTopic.aParagraphs.push_back(DecodeParagraphMeta(
                            OUString::fromUtf8(rParagraph.second.get_value<std::string>())));
                if (aTopic.aId.isEmpty())
                {
                    do
                        aTopic.aId = u"topic-"_ustr + OUString::number(++nGeneratedId);
                    while (aIds.count(aTopic.aId));
                }
                if (!aIds.insert(aTopic.aId).second)
                {
                    rError = u"The project file is damaged"_ustr;
                    return false;
                }
                if (aTopic.aTitle.isEmpty())
                    aTopic.aTitle = u"Untitled"_ustr;
                aTopics.push_back(std::move(aTopic));
            }
        if (aTopics.empty())
        {
            rError = u"The project has no topics"_ustr;
            return false;
        }
        auto findTopic = [&aTopics](const OUString& rId) -> GuideTopic*
        {
            for (GuideTopic& rTopic : aTopics)
                if (rTopic.aId == rId)
                    return &rTopic;
            return nullptr;
        };
        for (GuideTopic& rTopic : aTopics)
            if (!rTopic.aParent.isEmpty()
                && (rTopic.aParent == rTopic.aId || !aIds.count(rTopic.aParent)))
                rTopic.aParent.clear();
        for (GuideTopic& rTopic : aTopics)
        {
            std::set<OUString> aSeen;
            GuideTopic* pTopic = &rTopic;
            while (!pTopic->aParent.isEmpty())
            {
                const OUString aParentId = pTopic->aParent;
                if (aParentId == rTopic.aId || !aSeen.insert(aParentId).second)
                {
                    rTopic.aParent.clear();
                    break;
                }
                pTopic = findTopic(aParentId);
                if (!pTopic)
                {
                    rTopic.aParent.clear();
                    break;
                }
            }
        }
        maTopics = std::move(aTopics);
        msUrl = rUrl;
        mbModified = false;
        mnNextId = 1;
        for (const GuideTopic& rTopic : maTopics)
            mnNextId = std::max(mnNextId, IdNumber(rTopic.aId) + 1);
        return true;
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("guide", "unreadable project " << rUrl << ": " << rException.what());
        rError = u"The project file is damaged"_ustr;
        return false;
    }
}

bool GuideProject::Save(const OUString& rUrl, OUString& rError)
{
    try
    {
        pt::ptree aTree;
        aTree.put("format", ProjectFormat);
        aTree.put("version", FormatVersion);
        pt::ptree aTopics;
        for (const GuideTopic& rTopic : maTopics)
        {
            pt::ptree aNode;
            aNode.put("id", Utf8(rTopic.aId));
            aNode.put("title", Utf8(rTopic.aTitle));
            aNode.put("parent", Utf8(rTopic.aParent));
            aNode.put("content", Utf8(rTopic.aContent));
            if (!rTopic.aParagraphs.empty())
            {
                pt::ptree aParagraphs;
                for (const ParagraphMeta& rMeta : rTopic.aParagraphs)
                {
                    pt::ptree aEntry;
                    aEntry.put_value(Utf8(EncodeParagraphMeta(rMeta)));
                    aParagraphs.push_back({"", aEntry});
                }
                aNode.add_child("paragraphs", aParagraphs);
            }
            aTopics.push_back({"", aNode});
        }
        aTree.add_child("topics", aTopics);
        std::ostringstream aStream;
        pt::write_json(aStream, aTree);
        const std::string aJson = aStream.str();
        const OUString aTemp = rUrl + u".tmp"_ustr;
        if (!WriteFile(aTemp, OString(aJson.c_str(), aJson.size())))
        {
            rError = u"Cannot write the project file"_ustr;
            return false;
        }
        if (osl::File::move(aTemp, rUrl) != osl::FileBase::E_None)
        {
            osl::File::remove(aTemp);
            rError = u"Cannot write the project file"_ustr;
            return false;
        }
        msUrl = rUrl;
        mbModified = false;
        return true;
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("guide", "cannot write project " << rUrl << ": " << rException.what());
        rError = u"Cannot write the project file"_ustr;
        return false;
    }
}

OUString GuideProject::DisplayName() const
{
    if (msUrl.isEmpty())
        return u"Untitled"_ustr;
    const OUString aTail = msUrl.copy(msUrl.lastIndexOf('/') + 1);
    return rtl::Uri::decode(aTail, rtl_UriDecodeWithCharset, RTL_TEXTENCODING_UTF8);
}

GuideTopic* GuideProject::Find(const OUString& rId)
{
    for (GuideTopic& rTopic : maTopics)
        if (rTopic.aId == rId)
            return &rTopic;
    return nullptr;
}

const GuideTopic* GuideProject::Find(const OUString& rId) const
{
    for (const GuideTopic& rTopic : maTopics)
        if (rTopic.aId == rId)
            return &rTopic;
    return nullptr;
}

void GuideProject::RemoveWithChildren(const OUString& rId)
{
    std::vector<OUString> aToRemove{ rId };
    for (size_t i = 0; i < aToRemove.size(); ++i)
        for (const GuideTopic& rTopic : maTopics)
            if (rTopic.aParent == aToRemove[i]
                && std::find(aToRemove.begin(), aToRemove.end(), rTopic.aId) == aToRemove.end())
                aToRemove.push_back(rTopic.aId);
    maTopics.erase(std::remove_if(maTopics.begin(), maTopics.end(),
                                  [&](const GuideTopic& rTopic)
                                  {
                                      return std::find(aToRemove.begin(), aToRemove.end(),
                                                       rTopic.aId)
                                             != aToRemove.end();
                                  }),
                   maTopics.end());
}

OUString GuideProject::NewId()
{
    for (;;)
    {
        const OUString aId = u"topic-"_ustr + OUString::number(mnNextId++);
        if (!Find(aId))
            return aId;
    }
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
