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
#include <rtl/bootstrap.hxx>
#include <rtl/strbuf.hxx>
#include <rtl/uri.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <algorithm>
#include <set>
#include <cstring>
#include <ctime>
#include <sstream>

namespace guide
{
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

namespace
{
namespace pt = boost::property_tree;

constexpr char ProjectFormat[] = "librestudio-guide-project";
constexpr char FormatVersion[] = "4";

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

bool GetBool(const pt::ptree& rTree, const char* pKey, bool bDefault)
{
    if (auto aValue = rTree.get_optional<std::string>(pKey))
    {
        const OUString aText = OUString::fromUtf8(*aValue).trim().toAsciiLowerCase();
        if (aText == u"true" || aText == u"1" || aText == u"yes")
            return true;
        if (aText == u"false" || aText == u"0" || aText == u"no")
            return false;
    }
    return bDefault;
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
                   std::vector<GuideSnippet>& rSnippets, GuideProjectSettings& rSettings,
                   OUString& rError)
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
        const std::string aVersion = aTree.get<std::string>("version", "");
        if (aVersion != FormatVersion && aVersion != "3")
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
                aTopic.aKeywords = GetText(rNode, "keywords", OUString());
                aTopic.aDescription = GetText(rNode, "description", OUString());
                if (GetText(rNode, "status", OUString()).toAsciiLowerCase() == u"done")
                    aTopic.eStatus = TopicStatus::Done;
                aTopic.bExcluded = GetBool(rNode, "excluded", false);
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
        GuideProjectSettings aSettings;
        if (auto aProject = aTree.get_child_optional("project"))
        {
            aSettings.aTitle = GetText(*aProject, "title", OUString());
            aSettings.aVersion = GetText(*aProject, "version", aSettings.aVersion);
            aSettings.aAuthor = GetText(*aProject, "author", OUString());
            aSettings.aLanguage = GetText(*aProject, "language", aSettings.aLanguage);
            aSettings.aStartTopic = GetText(*aProject, "startTopic", OUString());
            aSettings.aTemplate = GetText(*aProject, "template", aSettings.aTemplate);
            if (aSettings.aTemplate.isEmpty())
                aSettings.aTemplate = u"classic"_ustr;
            aSettings.aCustomCss = GetText(*aProject, "customCss", OUString());
        }
        if (!aSettings.aStartTopic.isEmpty()
            && std::none_of(aTopics.begin(), aTopics.end(),
                            [&](const GuideTopic& rTopic)
                            { return rTopic.aId == aSettings.aStartTopic; }))
            aSettings.aStartTopic.clear();
        rTopics = std::move(aTopics);
        rSnippets = std::move(aSnippets);
        rSettings = std::move(aSettings);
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
                      const std::vector<GuideSnippet>& rSnippets,
                      const GuideProjectSettings& rSettings)
{
    pt::ptree aTree;
    aTree.put("format", ProjectFormat);
    aTree.put("version", FormatVersion);
    pt::ptree aProject;
    aProject.put("title", Utf8(rSettings.aTitle));
    aProject.put("version", Utf8(rSettings.aVersion));
    aProject.put("author", Utf8(rSettings.aAuthor));
    aProject.put("language", Utf8(rSettings.aLanguage));
    aProject.put("startTopic", Utf8(rSettings.aStartTopic));
    aProject.put("template", Utf8(rSettings.aTemplate));
    aProject.put("customCss", Utf8(rSettings.aCustomCss));
    aTree.add_child("project", aProject);
    pt::ptree aTopics;
    for (const GuideTopic& rTopic : rTopics)
    {
        pt::ptree aNode;
        aNode.put("id", Utf8(rTopic.aId));
        aNode.put("title", Utf8(rTopic.aTitle));
        aNode.put("parent", Utf8(rTopic.aParent));
        aNode.put("keywords", Utf8(rTopic.aKeywords));
        aNode.put("description", Utf8(rTopic.aDescription));
        aNode.put("status", rTopic.eStatus == TopicStatus::Done ? "done" : "draft");
        aNode.put("excluded", rTopic.bExcluded);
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

bool IsTopicDescendantOf(const std::vector<GuideTopic>& rTopics, const OUString& rMaybeChild,
                         const OUString& rAncestor)
{
    OUString aCurrent = rMaybeChild;
    std::set<OUString> aSeen;
    while (!aCurrent.isEmpty() && aSeen.insert(aCurrent).second)
    {
        if (aCurrent == rAncestor)
            return true;
        const GuideTopic* pTopic = nullptr;
        for (const GuideTopic& rTopic : rTopics)
            if (rTopic.aId == aCurrent)
            {
                pTopic = &rTopic;
                break;
            }
        if (!pTopic)
            break;
        aCurrent = pTopic->aParent;
    }
    return false;
}

std::vector<size_t> SiblingIndices(const std::vector<GuideTopic>& rTopics, const OUString& rParent)
{
    std::vector<size_t> aResult;
    for (size_t i = 0; i < rTopics.size(); ++i)
    {
        const bool bMatch = rParent.isEmpty() ? rTopics[i].aParent.isEmpty()
                                              : rTopics[i].aParent == rParent;
        if (bMatch)
            aResult.push_back(i);
    }
    return aResult;
}

size_t FindTopicIndex(const std::vector<GuideTopic>& rTopics, const OUString& rId)
{
    for (size_t i = 0; i < rTopics.size(); ++i)
        if (rTopics[i].aId == rId)
            return i;
    return rTopics.size();
}

bool IsTopicIdChar(sal_Unicode c)
{
    return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')
           || c == u'-' || c == u'_';
}

OUString ReplaceTopicLinks(const OUString& rText, const OUString& rOldId, const OUString& rNewId)
{
    const OUString aOld = u"topic:"_ustr + rOldId;
    const OUString aNew = u"topic:"_ustr + rNewId;
    OUStringBuffer aOut;
    sal_Int32 nPos = 0;
    while (nPos < rText.getLength())
    {
        const sal_Int32 nFound = rText.indexOf(aOld, nPos);
        if (nFound < 0)
        {
            aOut.append(rText.subView(nPos));
            break;
        }
        const sal_Int32 nEnd = nFound + aOld.getLength();
        const bool bBoundary = nEnd >= rText.getLength() || !IsTopicIdChar(rText[nEnd]);
        if (bBoundary)
        {
            aOut.append(rText.subView(nPos, nFound - nPos));
            aOut.append(aNew);
        }
        else
            aOut.append(rText.subView(nPos, nEnd - nPos));
        nPos = nEnd;
    }
    return aOut.makeStringAndClear();
}
}

namespace
{
bool CopyProjectTree(const OUString& rSrc, const OUString& rDst)
{
    if (osl::Directory::createPath(rDst) != osl::FileBase::E_None)
        return false;
    osl::Directory aDir(rSrc);
    if (aDir.open() != osl::FileBase::E_None)
        return false;
    bool bOk = true;
    osl::DirectoryItem aItem;
    while (aDir.getNextItem(aItem) == osl::FileBase::E_None)
    {
        osl::FileStatus aStatus(osl_FileStatus_Mask_FileName | osl_FileStatus_Mask_FileURL
                                | osl_FileStatus_Mask_Type);
        if (aItem.getFileStatus(aStatus) != osl::FileBase::E_None)
            continue;
        const OUString aChildSrc = aStatus.getFileURL();
        const OUString aChildDst = rDst + u"/"_ustr + aStatus.getFileName();
        if (aStatus.getFileType() == osl::FileStatus::Directory)
        {
            if (!CopyProjectTree(aChildSrc, aChildDst))
                bOk = false;
        }
        else
        {
            OString aBytes;
            if (!ReadFile(aChildSrc, aBytes) || !WriteFile(aChildDst, aBytes))
                bOk = false;
        }
    }
    aDir.close();
    return bOk;
}

void BackupProjectBeforeSave(const OUString& rUrl)
{
    if (rUrl.isEmpty() || !PathExists(rUrl))
        return;
    GuideProject aProbe;
    OUString aProbeError;
    if (!aProbe.Load(rUrl, aProbeError))
        return;
    OUString aProfile;
    if (!rtl::Bootstrap::get(u"UserInstallation"_ustr, aProfile) || aProfile.isEmpty())
        return;
    while (aProfile.getLength() > 1 && aProfile.endsWith(u"/"_ustr))
        aProfile = aProfile.copy(0, aProfile.getLength() - 1);
    const OUString aBackupDir = aProfile + u"/guide/backups"_ustr;
    if (!PathExists(aBackupDir)
        && osl::Directory::createPath(aBackupDir) != osl::FileBase::E_None)
        return;
    OUString aBase = rUrl;
    while (aBase.getLength() > 1 && aBase.endsWith(u"/"_ustr))
        aBase = aBase.copy(0, aBase.getLength() - 1);
    const sal_Int32 nSlash = aBase.lastIndexOf(u'/');
    if (nSlash >= 0)
        aBase = aBase.copy(nSlash + 1);
    aBase = rtl::Uri::decode(aBase, rtl_UriDecodeWithCharset, RTL_TEXTENCODING_UTF8);
    OUStringBuffer aNameBuf;
    for (sal_Int32 i = 0; i < aBase.getLength(); ++i)
    {
        const sal_Unicode c = aBase[i];
        if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')
            || c == u'-' || c == u'_' || c == u'.')
            aNameBuf.append(c);
        else
            aNameBuf.append(u'_');
    }
    OUString aName = aNameBuf.makeStringAndClear();
    if (aName.isEmpty())
        aName = u"project"_ustr;
    const std::time_t nNow = std::time(nullptr);
    std::tm aTm{};
#ifdef _WIN32
    localtime_s(&aTm, &nNow);
#else
    localtime_r(&nNow, &aTm);
#endif
    char aTimeBuf[32];
    std::strftime(aTimeBuf, sizeof(aTimeBuf), "%Y%m%d-%H%M%S", &aTm);
    const OUString aStamp = OUString::createFromAscii(aTimeBuf);
    OUString aBackupUrl;
    for (sal_Int32 nCounter = 1; nCounter < 1000; ++nCounter)
    {
        OUString aFileName = aName + u"-"_ustr + aStamp;
        if (nCounter > 1)
            aFileName += u"-"_ustr + OUString::number(nCounter);
        aFileName += u".lsguide"_ustr;
        const OUString aCandidate = aBackupDir + u"/"_ustr + aFileName;
        if (!PathExists(aCandidate))
        {
            aBackupUrl = aCandidate;
            break;
        }
    }
    if (aBackupUrl.isEmpty())
        return;
    if (aProbe.IsFolderUrl(rUrl))
        CopyProjectTree(rUrl, aBackupUrl);
    else
    {
        OString aBytes;
        if (ReadFile(rUrl, aBytes))
            WriteFile(aBackupUrl, aBytes);
    }
    std::vector<OUString> aExisting;
    osl::Directory aDir(aBackupDir);
    if (aDir.open() == osl::FileBase::E_None)
    {
        osl::DirectoryItem aItem;
        while (aDir.getNextItem(aItem) == osl::FileBase::E_None)
        {
            osl::FileStatus aStatus(osl_FileStatus_Mask_FileName | osl_FileStatus_Mask_FileURL);
            if (aItem.getFileStatus(aStatus) != osl::FileBase::E_None)
                continue;
            const OUString aFileName = aStatus.getFileName();
            const OUString aPrefix = aName + u"-"_ustr;
            if (aFileName.startsWith(aPrefix) && aFileName.endsWith(u".lsguide"_ustr))
                aExisting.push_back(aFileName);
        }
        aDir.close();
    }
    std::sort(aExisting.begin(), aExisting.end());
    while (aExisting.size() > 5)
    {
        RemoveRecursive(aBackupDir + u"/"_ustr + aExisting.front());
        aExisting.erase(aExisting.begin());
    }
}
}

GuideProject::GuideProject() { Reset(); }

void GuideProject::Reset()
{
    maTopics.clear();
    maSnippets.clear();
    maAssets.clear();
    maSettings = GuideProjectSettings();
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
    GuideProjectSettings aSettings;
    if (!ParseManifest(itManifest->second, aTopics, aSnippets, aSettings, rError))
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
    maSettings = std::move(aSettings);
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
        BackupProjectBeforeSave(aUrl);
        const OString aManifest = BuildManifest(maTopics, maSnippets, maSettings);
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

OUString GuideProject::ProjectTitle() const
{
    if (!maSettings.aTitle.isEmpty())
        return maSettings.aTitle;
    return DisplayName();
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

void GuideProject::ClearTopics()
{
    maTopics.clear();
    mnNextId = 1;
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

bool GuideProject::RenameTopicId(const OUString& rOldId, const OUString& rNewId, OUString& rError)
{
    if (!IsValidTopicId(rNewId))
    {
        rError = u"Topic id may contain only A-Z, a-z, 0-9, '-' and '_' and cannot be empty"_ustr;
        return false;
    }
    GuideTopic* pTopic = Find(rOldId);
    if (!pTopic || !IsValidTopicId(rOldId))
    {
        rError = u"Topic not found"_ustr;
        return false;
    }
    if (rOldId == rNewId)
        return true;
    if (Find(rNewId))
    {
        rError = u"A topic with this id already exists"_ustr;
        return false;
    }
    for (GuideTopic& rTopic : maTopics)
    {
        if (rTopic.aParent == rOldId)
            rTopic.aParent = rNewId;
        rTopic.aContent = ReplaceTopicLinks(rTopic.aContent, rOldId, rNewId);
    }
    for (GuideSnippet& rSnippet : maSnippets)
        rSnippet.aContent = ReplaceTopicLinks(rSnippet.aContent, rOldId, rNewId);
    if (maSettings.aStartTopic == rOldId)
        maSettings.aStartTopic = rNewId;
    pTopic = Find(rOldId);
    if (pTopic)
        pTopic->aId = rNewId;
    mnNextId = std::max(mnNextId, IdNumber(rNewId) + 1);
    return true;
}

bool GuideProject::MoveTopicUp(const OUString& rId)
{
    const size_t nTopic = FindTopicIndex(maTopics, rId);
    if (nTopic == maTopics.size())
        return false;
    const std::vector<size_t> aSiblings = SiblingIndices(maTopics, maTopics[nTopic].aParent);
    for (size_t i = 0; i < aSiblings.size(); ++i)
    {
        if (aSiblings[i] == nTopic)
        {
            if (i == 0)
                return false;
            std::swap(maTopics[aSiblings[i - 1]], maTopics[nTopic]);
            return true;
        }
    }
    return false;
}

bool GuideProject::MoveTopicDown(const OUString& rId)
{
    const size_t nTopic = FindTopicIndex(maTopics, rId);
    if (nTopic == maTopics.size())
        return false;
    const std::vector<size_t> aSiblings = SiblingIndices(maTopics, maTopics[nTopic].aParent);
    for (size_t i = 0; i < aSiblings.size(); ++i)
    {
        if (aSiblings[i] == nTopic)
        {
            if (i + 1 >= aSiblings.size())
                return false;
            std::swap(maTopics[aSiblings[i + 1]], maTopics[nTopic]);
            return true;
        }
    }
    return false;
}

bool GuideProject::PromoteTopic(const OUString& rId)
{
    const size_t nTopic = FindTopicIndex(maTopics, rId);
    if (nTopic == maTopics.size() || maTopics[nTopic].aParent.isEmpty())
        return false;
    const OUString aParentId = maTopics[nTopic].aParent;
    const size_t nParent = FindTopicIndex(maTopics, aParentId);
    if (nParent == maTopics.size())
        return false;
    maTopics[nTopic].aParent = maTopics[nParent].aParent;
    GuideTopic aMoved = std::move(maTopics[nTopic]);
    maTopics.erase(maTopics.begin() + nTopic);
    const size_t nParentAfter = FindTopicIndex(maTopics, aParentId);
    maTopics.insert(maTopics.begin() + nParentAfter + 1, std::move(aMoved));
    return true;
}

bool GuideProject::DemoteTopic(const OUString& rId)
{
    const size_t nTopic = FindTopicIndex(maTopics, rId);
    if (nTopic == maTopics.size())
        return false;
    const std::vector<size_t> aSiblings = SiblingIndices(maTopics, maTopics[nTopic].aParent);
    for (size_t i = 0; i < aSiblings.size(); ++i)
    {
        if (aSiblings[i] != nTopic)
            continue;
        if (i == 0)
            return false;
        const OUString aPrevId = maTopics[aSiblings[i - 1]].aId;
        maTopics[nTopic].aParent = aPrevId;
        GuideTopic aMoved = std::move(maTopics[nTopic]);
        maTopics.erase(maTopics.begin() + nTopic);
        const size_t nPrev = FindTopicIndex(maTopics, aPrevId);
        size_t nInsert = nPrev + 1;
        for (size_t k = 0; k < maTopics.size(); ++k)
            if (maTopics[k].aParent == aPrevId && k + 1 > nInsert)
                nInsert = k + 1;
        maTopics.insert(maTopics.begin() + nInsert, std::move(aMoved));
        return true;
    }
    return false;
}

OUString GuideProject::DuplicateTopic(const OUString& rId)
{
    const size_t nTopic = FindTopicIndex(maTopics, rId);
    if (nTopic == maTopics.size())
        return {};
    GuideTopic aCopy = maTopics[nTopic];
    aCopy.aId = NewId();
    if (!aCopy.aTitle.isEmpty())
        aCopy.aTitle += u" (copy)"_ustr;
    const OUString aNewId = aCopy.aId;
    maTopics.insert(maTopics.begin() + nTopic + 1, std::move(aCopy));
    return aNewId;
}

bool GuideProject::MoveTopicTo(const OUString& rId, const OUString& rNewParent, sal_Int32 nIndex)
{
    const size_t nTopic = FindTopicIndex(maTopics, rId);
    if (nTopic == maTopics.size())
        return false;
    if (!rNewParent.isEmpty()
        && (rNewParent == rId || !Find(rNewParent)
            || IsTopicDescendantOf(maTopics, rNewParent, rId)))
        return false;
    GuideTopic aMoved = maTopics[nTopic];
    aMoved.aParent = rNewParent;
    maTopics.erase(maTopics.begin() + nTopic);
    const std::vector<size_t> aSiblings = SiblingIndices(maTopics, rNewParent);
    if (nIndex < 0 || nIndex > static_cast<sal_Int32>(aSiblings.size()))
        nIndex = static_cast<sal_Int32>(aSiblings.size());
    size_t nInsert = maTopics.size();
    if (aSiblings.empty())
    {
        if (!rNewParent.isEmpty())
        {
            const size_t nParent = FindTopicIndex(maTopics, rNewParent);
            if (nParent < maTopics.size())
                nInsert = nParent + 1;
        }
    }
    else if (nIndex >= static_cast<sal_Int32>(aSiblings.size()))
        nInsert = aSiblings.back() + 1;
    else
        nInsert = aSiblings[nIndex];
    maTopics.insert(maTopics.begin() + nInsert, std::move(aMoved));
    return true;
}

bool GuideProject::CanMoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                                        bool bAfter) const
{
    if (FindTopicIndex(maTopics, rId) == maTopics.size())
        return false;
    if (rTargetId.isEmpty())
        return true;
    if (rTargetId == rId)
        return false;
    const GuideTopic* pTarget = Find(rTargetId);
    if (!pTarget)
        return false;
    if (bInto)
        return !IsTopicDescendantOf(maTopics, rTargetId, rId);
    const OUString& rParent = pTarget->aParent;
    return rParent.isEmpty()
           || (rParent != rId && !IsTopicDescendantOf(maTopics, rParent, rId));
}

bool GuideProject::MoveTopicRelative(const OUString& rId, const OUString& rTargetId, bool bInto,
                                     bool bAfter)
{
    if (!CanMoveTopicRelative(rId, rTargetId, bInto, bAfter))
        return false;
    if (rTargetId.isEmpty())
        return MoveTopicTo(rId, OUString(), -1);
    if (bInto)
        return MoveTopicTo(rId, rTargetId, -1);
    const GuideTopic* pTarget = Find(rTargetId);
    if (!pTarget)
        return false;
    const OUString aParent = pTarget->aParent;
    std::vector<const GuideTopic*> aSiblings;
    for (const GuideTopic& rTopic : maTopics)
        if (rTopic.aId != rId && rTopic.aParent == aParent)
            aSiblings.push_back(&rTopic);
    for (size_t i = 0; i < aSiblings.size(); ++i)
        if (aSiblings[i]->aId == rTargetId)
            return MoveTopicTo(rId, aParent, static_cast<sal_Int32>(i) + (bAfter ? 1 : 0));
    return false;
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

bool GuideProject::ReadCustomCss(OString& rData) const
{
    if (maSettings.aCustomCss.isEmpty())
        return false;
    if (const OString* pData = FindAsset(maSettings.aCustomCss))
    {
        rData = *pData;
        return true;
    }
    if (!msUrl.isEmpty() && IsFolderUrl(msUrl))
    {
        OUString aRelative = maSettings.aCustomCss;
        while (aRelative.startsWith(u"/"))
            aRelative = aRelative.copy(1);
        if (!aRelative.isEmpty() && aRelative.indexOf(u"..") < 0)
            return ReadFile(NormalizeUrl(msUrl) + u"/" + aRelative, rData);
    }
    return false;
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
