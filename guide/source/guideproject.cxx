/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideproject.hxx"
#include "guidezip.hxx"

#include <osl/detail/file.h>
#include <osl/file.hxx>
#include <rtl/strbuf.hxx>
#include <rtl/uri.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <algorithm>
#include <set>
#include <cstring>
#include <sstream>

namespace guide
{
namespace
{
namespace pt = boost::property_tree;

constexpr char ProjectFormat[] = "librestudio-guide-project";
constexpr char FormatVersion[] = "3";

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
    sal_Int32 nTotal = 0;
    osl::FileBase::RC eRC = osl::FileBase::E_None;
    while (nTotal < rBytes.getLength())
    {
        sal_uInt64 nWritten = 0;
        eRC = aFile.write(rBytes.getStr() + nTotal, rBytes.getLength() - nTotal, nWritten);
        if (eRC != osl::FileBase::E_None || nWritten == 0)
            break;
        nTotal += static_cast<sal_Int32>(nWritten);
    }
    aFile.close();
    return eRC == osl::FileBase::E_None && nTotal == rBytes.getLength();
}

bool PathExists(const OUString& rUrl)
{
    osl::DirectoryItem aItem;
    return osl::DirectoryItem::get(rUrl, aItem) == osl::FileBase::E_None;
}

bool RemoveRecursive(const OUString& rUrl)
{
    if (!PathExists(rUrl))
        return true;
    osl::Directory aDir(rUrl);
    if (aDir.open() == osl::FileBase::E_None)
    {
        osl::DirectoryItem aItem;
        while (aDir.getNextItem(aItem) == osl::FileBase::E_None)
        {
            osl::FileStatus aStatus(osl_FileStatus_Mask_FileURL | osl_FileStatus_Mask_Type);
            if (aItem.getFileStatus(aStatus) != osl::FileBase::E_None)
                continue;
            RemoveRecursive(aStatus.getFileURL());
        }
        aDir.close();
        return osl::Directory::remove(rUrl) == osl::FileBase::E_None;
    }
    return osl::File::remove(rUrl) == osl::FileBase::E_None;
}

OUString NormalizeUrl(OUString aUrl)
{
    while (aUrl.getLength() > 1 && aUrl.endsWith("/") && !aUrl.endsWith(u"://"_ustr))
        aUrl = aUrl.copy(0, aUrl.getLength() - 1);
    return aUrl;
}

bool IsValidTopicId(const OUString& rId)
{
    if (rId.isEmpty() || rId.getLength() > 128)
        return false;
    for (sal_Int32 i = 0; i < rId.getLength(); ++i)
    {
        const sal_Unicode c = rId[i];
        const bool bOk = (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z')
                         || (c >= u'0' && c <= u'9') || c == u'-' || c == u'_';
        if (!bOk)
            return false;
    }
    return true;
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

bool ParseManifest(const OString& rBytes, std::vector<GuideTopic>& rTopics,
                   std::vector<GuideSnippet>& rSnippets, OUString& rError)
{
    try
    {
        pt::ptree aTree;
        std::istringstream aStream(std::string(rBytes.getStr(), rBytes.getLength()));
        pt::read_json(aStream, aTree);
        if (aTree.get<std::string>("format", "") != ProjectFormat)
        {
            rError = u"Not a LibreStudio Guide project"_ustr;
            return false;
        }
        if (aTree.get<std::string>("version", "") != FormatVersion)
        {
            rError = u"This project format is not supported"_ustr;
            return false;
        }
        std::vector<GuideTopic> aTopics;
        std::set<OUString> aIds;
        sal_Int32 nGeneratedId = 0;
        if (auto aList = aTree.get_child_optional("topics"))
        {
            for (const auto& rEntry : *aList)
            {
                const pt::ptree& rNode = rEntry.second;
                GuideTopic aTopic;
                aTopic.aId = GetText(rNode, "id", OUString());
                aTopic.aTitle = GetText(rNode, "title", OUString());
                aTopic.aParent = GetText(rNode, "parent", OUString());
                if (aTopic.aId.isEmpty())
                {
                    do
                        aTopic.aId = u"topic-"_ustr + OUString::number(++nGeneratedId);
                    while (aIds.count(aTopic.aId));
                }
                if (!IsValidTopicId(aTopic.aId))
                {
                    rError = u"The project file is damaged"_ustr;
                    return false;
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
        std::vector<GuideSnippet> aSnippets;
        std::set<OUString> aSnippetIds;
        sal_Int32 nGeneratedSnippetId = 0;
        if (auto aList = aTree.get_child_optional("snippets"))
        {
            for (const auto& rEntry : *aList)
            {
                const pt::ptree& rNode = rEntry.second;
                GuideSnippet aSnippet;
                aSnippet.aId = GetText(rNode, "id", OUString());
                aSnippet.aTitle = GetText(rNode, "title", OUString());
                if (aSnippet.aId.isEmpty())
                {
                    do
                        aSnippet.aId = u"snippet-"_ustr + OUString::number(++nGeneratedSnippetId);
                    while (aSnippetIds.count(aSnippet.aId));
                }
                if (!IsValidTopicId(aSnippet.aId) || !aSnippetIds.insert(aSnippet.aId).second)
                {
                    rError = u"The project file is damaged"_ustr;
                    return false;
                }
                if (aSnippet.aTitle.isEmpty())
                    aSnippet.aTitle = u"Untitled"_ustr;
                aSnippets.push_back(std::move(aSnippet));
            }
        }
        rTopics = std::move(aTopics);
        rSnippets = std::move(aSnippets);
        return true;
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("guide", "unreadable project manifest: " << rException.what());
        rError = u"The project file is damaged"_ustr;
        return false;
    }
}

OString BuildManifest(const std::vector<GuideTopic>& rTopics,
                      const std::vector<GuideSnippet>& rSnippets)
{
    pt::ptree aTree;
    aTree.put("format", ProjectFormat);
    aTree.put("version", FormatVersion);
    pt::ptree aTopics;
    for (const GuideTopic& rTopic : rTopics)
    {
        pt::ptree aNode;
        aNode.put("id", Utf8(rTopic.aId));
        aNode.put("title", Utf8(rTopic.aTitle));
        aNode.put("parent", Utf8(rTopic.aParent));
        aTopics.push_back({"", aNode});
    }
    aTree.add_child("topics", aTopics);
    if (!rSnippets.empty())
    {
        pt::ptree aSnippets;
        for (const GuideSnippet& rSnippet : rSnippets)
        {
            pt::ptree aNode;
            aNode.put("id", Utf8(rSnippet.aId));
            aNode.put("title", Utf8(rSnippet.aTitle));
            aSnippets.push_back({"", aNode});
        }
        aTree.add_child("snippets", aSnippets);
    }
    std::ostringstream aStream;
    pt::write_json(aStream, aTree);
    const std::string aJson = aStream.str();
    return OString(aJson.c_str(), static_cast<sal_Int32>(aJson.size()));
}

bool LoadAssetDirectory(const OUString& rDirUrl, const OUString& rPrefix,
                        std::map<OUString, OString>& rAssets)
{
    osl::Directory aDir(rDirUrl);
    if (aDir.open() != osl::FileBase::E_None)
        return false;
    osl::DirectoryItem aItem;
    while (aDir.getNextItem(aItem) == osl::FileBase::E_None)
    {
        osl::FileStatus aStatus(osl_FileStatus_Mask_FileURL | osl_FileStatus_Mask_Type
                                | osl_FileStatus_Mask_FileName);
        if (aItem.getFileStatus(aStatus) != osl::FileBase::E_None)
            continue;
        const OUString aName = aStatus.getFileName();
        if (aName.isEmpty())
            continue;
        if (aStatus.isDirectory())
        {
            LoadAssetDirectory(rDirUrl + u"/"_ustr + aName, rPrefix + aName + u"/"_ustr,
                               rAssets);
        }
        else
        {
            OString aData;
            if (ReadFile(aStatus.getFileURL(), aData))
                rAssets[rPrefix + aName] = std::move(aData);
        }
    }
    aDir.close();
    return true;
}

OUString AssetFileName(const OUString& rSuggestedName)
{
    OUString aTail = rSuggestedName;
    const sal_Int32 nSlash = aTail.lastIndexOf('/');
    if (nSlash >= 0)
        aTail = aTail.copy(nSlash + 1);
    aTail = rtl::Uri::decode(aTail, rtl_UriDecodeWithCharset, RTL_TEXTENCODING_UTF8);
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < aTail.getLength(); ++i)
    {
        const sal_Unicode c = aTail[i];
        if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')
            || c == u'-' || c == u'_' || c == u'.')
            aOut.append(c);
        else
            aOut.append(u'_');
    }
    OUString aName = aOut.makeStringAndClear();
    while (aName.startsWith(u"."))
        aName = aName.copy(1);
    if (aName.isEmpty())
        aName = u"image"_ustr;
    return aName;
}
}

GuideProject::GuideProject() { Reset(); }

void GuideProject::Reset()
{
    maTopics.clear();
    maSnippets.clear();
    maAssets.clear();
    msUrl.clear();
    mbModified = false;
    mnNextId = 2;
    GuideTopic aFirst;
    aFirst.aId = u"topic-1"_ustr;
    aFirst.aTitle = u"Introduction"_ustr;
    maTopics.push_back(std::move(aFirst));
}

bool GuideProject::IsFolderUrl(const OUString& rUrl)
{
    if (rUrl.isEmpty() || rUrl.endsWith(u"/"_ustr))
        return true;
    osl::Directory aDir(NormalizeUrl(rUrl));
    if (aDir.open() == osl::FileBase::E_None)
    {
        aDir.close();
        return true;
    }
    return false;
}

bool GuideProject::Load(const OUString& rUrl, OUString& rError)
{
    const OUString aUrl = NormalizeUrl(rUrl);
    std::map<OUString, OString> aEntries;
    if (IsFolderUrl(aUrl))
    {
        if (!ReadFile(aUrl + u"/project.json"_ustr, aEntries[u"project.json"_ustr]))
        {
            rError = u"Not a LibreStudio Guide project"_ustr;
            return false;
        }
        osl::Directory aTopicsDir(aUrl + u"/topics"_ustr);
        if (aTopicsDir.open() == osl::FileBase::E_None)
        {
            aTopicsDir.close();
            LoadAssetDirectory(aUrl + u"/topics"_ustr, u"topics/"_ustr, aEntries);
        }
        osl::Directory aSnippetsDir(aUrl + u"/snippets"_ustr);
        if (aSnippetsDir.open() == osl::FileBase::E_None)
        {
            aSnippetsDir.close();
            LoadAssetDirectory(aUrl + u"/snippets"_ustr, u"snippets/"_ustr, aEntries);
        }
        osl::Directory aAssetsDir(aUrl + u"/assets"_ustr);
        if (aAssetsDir.open() == osl::FileBase::E_None)
        {
            aAssetsDir.close();
            LoadAssetDirectory(aUrl + u"/assets"_ustr, u"assets/"_ustr, aEntries);
        }
    }
    else
    {
        OString aBytes;
        if (!ReadFile(aUrl, aBytes))
        {
            rError = u"Cannot read the project file"_ustr;
            return false;
        }
        std::vector<ZipEntry> aZipEntries;
        if (!ReadZip(aBytes, aZipEntries, rError))
            return false;
        for (ZipEntry& rEntry : aZipEntries)
            aEntries[OStringToOUString(rEntry.aName, RTL_TEXTENCODING_UTF8)]
                = std::move(rEntry.aData);
    }
    auto itManifest = aEntries.find(u"project.json"_ustr);
    if (itManifest == aEntries.end())
    {
        rError = u"Not a LibreStudio Guide project"_ustr;
        return false;
    }
    std::vector<GuideTopic> aTopics;
    std::vector<GuideSnippet> aSnippets;
    if (!ParseManifest(itManifest->second, aTopics, aSnippets, rError))
        return false;
    std::map<OUString, OString> aAssets;
    for (const auto& [rName, rData] : aEntries)
    {
        if (rName.startsWith(u"topics/") || rName.startsWith(u"snippets/"))
            continue;
        if (rName.startsWith(u"assets/"))
            aAssets[rName] = rData;
    }
    for (GuideTopic& rTopic : aTopics)
    {
        if (auto it = aEntries.find(u"topics/"_ustr + rTopic.aId + u".md"_ustr);
            it != aEntries.end())
            rTopic.aContent = OStringToOUString(it->second, RTL_TEXTENCODING_UTF8);
    }
    for (GuideSnippet& rSnippet : aSnippets)
    {
        if (auto it = aEntries.find(u"snippets/"_ustr + rSnippet.aId + u".txt"_ustr);
            it != aEntries.end())
            rSnippet.aContent = OStringToOUString(it->second, RTL_TEXTENCODING_UTF8);
    }
    maTopics = std::move(aTopics);
    maSnippets = std::move(aSnippets);
    maAssets = std::move(aAssets);
    msUrl = aUrl;
    mbModified = false;
    mnNextId = 1;
    for (const GuideTopic& rTopic : maTopics)
        mnNextId = std::max(mnNextId, IdNumber(rTopic.aId) + 1);
    return true;
}

bool GuideProject::Save(const OUString& rUrl, OUString& rError)
{
    const bool bFolder = rUrl.endsWith(u"/"_ustr) || IsFolderUrl(rUrl);
    const OUString aUrl = NormalizeUrl(rUrl);
    try
    {
        const OString aManifest = BuildManifest(maTopics, maSnippets);
        if (bFolder)
        {
            if (PathExists(aUrl))
            {
                OString aExisting;
                bool bGuideProject = ReadFile(aUrl + u"/project.json"_ustr, aExisting)
                                     && aExisting.indexOf(ProjectFormat) >= 0;
                if (!bGuideProject)
                {
                    osl::Directory aDir(aUrl);
                    bool bEmpty = true;
                    if (aDir.open() == osl::FileBase::E_None)
                    {
                        osl::DirectoryItem aItem;
                        bEmpty = aDir.getNextItem(aItem) != osl::FileBase::E_None;
                        aDir.close();
                    }
                    if (!bEmpty)
                    {
                        rError = u"The destination folder is not empty"_ustr;
                        return false;
                    }
                }
            }
            const OUString aTemp = aUrl + u".tmp"_ustr;
            RemoveRecursive(aTemp);
            if (osl::Directory::createPath(aTemp + u"/topics"_ustr) != osl::FileBase::E_None
                || !WriteFile(aTemp + u"/project.json"_ustr, aManifest))
            {
                RemoveRecursive(aTemp);
                rError = u"Cannot write the project folder"_ustr;
                return false;
            }
            for (const GuideTopic& rTopic : maTopics)
            {
                if (!WriteFile(aTemp + u"/topics/"_ustr + rTopic.aId + u".md"_ustr,
                               OString(OUStringToOString(rTopic.aContent,
                                                         RTL_TEXTENCODING_UTF8))))
                {
                    RemoveRecursive(aTemp);
                    rError = u"Cannot write the project folder"_ustr;
                    return false;
                }
            }
            for (const GuideSnippet& rSnippet : maSnippets)
            {
                if (!WriteFile(aTemp + u"/snippets/"_ustr + rSnippet.aId + u".txt"_ustr,
                               OUStringToOString(rSnippet.aContent, RTL_TEXTENCODING_UTF8)))
                {
                    RemoveRecursive(aTemp);
                    rError = u"Cannot write the project folder"_ustr;
                    return false;
                }
            }
            for (const auto& [rName, rData] : maAssets)
            {
                if (!WriteFile(aTemp + u"/"_ustr + rName, rData))
                {
                    RemoveRecursive(aTemp);
                    rError = u"Cannot write the project folder"_ustr;
                    return false;
                }
            }
            const OUString aBackup = aUrl + u".old"_ustr;
            RemoveRecursive(aBackup);
            const bool bHadOld = PathExists(aUrl);
            if (bHadOld && osl::File::move(aUrl, aBackup) != osl::FileBase::E_None)
            {
                RemoveRecursive(aTemp);
                rError = u"Cannot write the project folder"_ustr;
                return false;
            }
            if (osl::File::move(aTemp, aUrl) != osl::FileBase::E_None)
            {
                if (bHadOld)
                    osl::File::move(aBackup, aUrl);
                RemoveRecursive(aTemp);
                rError = u"Cannot write the project folder"_ustr;
                return false;
            }
            if (bHadOld)
                RemoveRecursive(aBackup);
        }
        else
        {
            std::vector<ZipEntry> aEntries;
            aEntries.push_back({ OString("project.json"), aManifest });
            for (const GuideTopic& rTopic : maTopics)
            {
                ZipEntry aEntry;
                aEntry.aName = OString("topics/") + OUStringToOString(rTopic.aId,
                                                                      RTL_TEXTENCODING_UTF8)
                               + ".md";
                aEntry.aData = OUStringToOString(rTopic.aContent, RTL_TEXTENCODING_UTF8);
                aEntries.push_back(std::move(aEntry));
            }
            for (const GuideSnippet& rSnippet : maSnippets)
            {
                ZipEntry aEntry;
                aEntry.aName = OString("snippets/")
                               + OUStringToOString(rSnippet.aId, RTL_TEXTENCODING_UTF8)
                               + ".txt";
                aEntry.aData = OUStringToOString(rSnippet.aContent, RTL_TEXTENCODING_UTF8);
                aEntries.push_back(std::move(aEntry));
            }
            for (const auto& [rName, rData] : maAssets)
            {
                ZipEntry aEntry;
                aEntry.aName = OUStringToOString(rName, RTL_TEXTENCODING_UTF8);
                aEntry.aData = rData;
                aEntries.push_back(std::move(aEntry));
            }
            OString aZip;
            if (!WriteZip(aEntries, aZip, rError))
                return false;
            const OUString aTemp = aUrl + u".tmp"_ustr;
            if (!WriteFile(aTemp, aZip))
            {
                rError = u"Cannot write the project file"_ustr;
                return false;
            }
            if (osl::File::move(aTemp, aUrl) != osl::FileBase::E_None)
            {
                osl::File::remove(aTemp);
                rError = u"Cannot write the project file"_ustr;
                return false;
            }
        }
        msUrl = aUrl;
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
    OUString aTail = msUrl.copy(msUrl.lastIndexOf('/') + 1);
    if (aTail.isEmpty() && msUrl.getLength() > 1)
    {
        OUString aTrimmed = msUrl.copy(0, msUrl.getLength() - 1);
        aTail = aTrimmed.copy(aTrimmed.lastIndexOf('/') + 1);
    }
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

const OString* GuideProject::FindAsset(const OUString& rPath) const
{
    auto it = maAssets.find(rPath);
    if (it == maAssets.end())
        return nullptr;
    return &it->second;
}

OUString GuideProject::AddAsset(const OString& rData, const OUString& rSuggestedName)
{
    for (const auto& [rKey, rExisting] : maAssets)
    {
        if (rExisting.getLength() == rData.getLength()
            && (rData.isEmpty()
                || std::memcmp(rExisting.getStr(), rData.getStr(), rData.getLength()) == 0))
        {
            const sal_Int32 nDotExisting = rKey.lastIndexOf(u'.');
            const sal_Int32 nDotNew = rSuggestedName.lastIndexOf(u'.');
            const OUString aExistingExt
                = nDotExisting >= 0 ? rKey.copy(nDotExisting).toAsciiLowerCase() : OUString();
            const OUString aNewExt = nDotNew >= 0
                                         ? rSuggestedName.copy(nDotNew).toAsciiLowerCase()
                                         : OUString();
            if (aExistingExt == aNewExt)
                return rKey;
        }
    }
    const OUString aBase = AssetFileName(rSuggestedName);
    OUString aExtension;
    OUString aStem = aBase;
    const sal_Int32 nDot = aBase.lastIndexOf('.');
    if (nDot > 0)
    {
        aStem = aBase.copy(0, nDot);
        aExtension = aBase.copy(nDot);
    }
    OUString aName = aBase;
    sal_Int32 nCounter = 2;
    while (maAssets.count(u"assets/"_ustr + aName))
    {
        aName = aStem + u"-"_ustr + OUString::number(nCounter++) + aExtension;
    }
    const OUString aKey = u"assets/"_ustr + aName;
    maAssets[aKey] = rData;
    return aKey;
}
GuideSnippet* GuideProject::FindSnippet(const OUString& rId)
{
    for (GuideSnippet& rSnippet : maSnippets)
        if (rSnippet.aId == rId)
            return &rSnippet;
    return nullptr;
}

const GuideSnippet* GuideProject::FindSnippet(const OUString& rId) const
{
    for (const GuideSnippet& rSnippet : maSnippets)
        if (rSnippet.aId == rId)
            return &rSnippet;
    return nullptr;
}

GuideSnippet& GuideProject::AddSnippet(const OUString& rTitle, const OUString& rContent)
{
    GuideSnippet aSnippet;
    for (sal_Int32 n = 1;; ++n)
    {
        const OUString aId = u"snippet-"_ustr + OUString::number(n);
        if (!FindSnippet(aId))
        {
            aSnippet.aId = aId;
            break;
        }
    }
    aSnippet.aTitle = rTitle.trim().isEmpty() ? u"Untitled"_ustr : rTitle.trim();
    aSnippet.aContent = rContent;
    maSnippets.push_back(std::move(aSnippet));
    return maSnippets.back();
}

void GuideProject::RemoveSnippet(const OUString& rId)
{
    maSnippets.erase(std::remove_if(maSnippets.begin(), maSnippets.end(),
                                    [&](const GuideSnippet& rSnippet)
                                    { return rSnippet.aId == rId; }),
                     maSnippets.end());
}

}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
