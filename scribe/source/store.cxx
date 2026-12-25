/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "store.hxx"

// The encoding table, so that a file can be written in the encoding its document
// says it has rather than in whatever this file happened to be written for.
#include "encoding.hxx"

// osl_File_OpenFlag_Trunc and _NoExcl, which osl/file.h itself does not name.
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
#include <ctime>
#include <sstream>

namespace scribe
{
namespace
{
namespace pt = boost::property_tree;

constexpr char SessionFormat[] = "librestudio-scribe-session";
constexpr char LaunchFormat[] = "librestudio-scribe-launches";
constexpr char RecentFilesFormat[] = "librestudio-scribe-recent-files";
constexpr char FormatVersion[] = "1";

OUString Utf8ToUrlName(const OUString& rName)
{
    // A document's name is free to hold spaces and '#'; a URL's last segment
    // is not, so it goes in encoded and comes back decoded (the same pair
    // code/source/editormdipanel.cxx's DisplayNameOf reads with).
    return rtl::Uri::encode(rName, rtl_UriCharClassUric, rtl_UriEncodeIgnoreEscapes,
                            RTL_TEXTENCODING_UTF8);
}

OUString UrlNameToUtf8(const OUString& rUrl)
{
    const OUString aTail = rUrl.copy(rUrl.lastIndexOf('/') + 1);
    return rtl::Uri::decode(aTail, rtl_UriDecodeWithCharset, RTL_TEXTENCODING_UTF8);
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

bool Exists(const OUString& rUrl)
{
    osl::DirectoryItem aItem;
    return osl::DirectoryItem::get(rUrl, aItem) == osl::FileBase::E_None;
}

void CreateDirectoryOf(const OUString& rUrl)
{
    osl::Directory::createPath(rUrl.copy(0, rUrl.lastIndexOf('/')));
}

OUString SessionUrl()
{
    const OUString aDir = ScribeDirectory();
    return aDir.isEmpty() ? OUString() : aDir + "/session.json";
}

OUString LaunchHistoryUrl()
{
    const OUString aDir = ScribeDirectory();
    return aDir.isEmpty() ? OUString() : aDir + "/launch_history.json";
}

OUString RecentFilesUrl()
{
    const OUString aDir = ScribeDirectory();
    return aDir.isEmpty() ? OUString() : aDir + "/recent_files.json";
}
}

OUString ScribeDirectory()
{
    OUString aProfile;
    if (!rtl::Bootstrap::get(u"UserInstallation"_ustr, aProfile) || aProfile.isEmpty())
        return {};
    while (aProfile.getLength() > 1 && aProfile.endsWith("/"))
        aProfile = aProfile.copy(0, aProfile.getLength() - 1);
    return aProfile + "/scribe";
}

OUString BackupDirectory()
{
    const OUString aDir = ScribeDirectory();
    return aDir.isEmpty() ? OUString() : aDir + "/backup";
}

OUString ScratchDirectory()
{
    const OUString aDir = ScribeDirectory();
    return aDir.isEmpty() ? OUString() : aDir + "/scratch";
}

OUString UntitledName(sal_Int32 nNumber)
{
    return u"New "_ustr + OUString::number(nNumber);
}

OUString UrlOfUntitled(sal_Int32 nNumber)
{
    const OUString aDir = ScratchDirectory();
    if (aDir.isEmpty())
        return {};
    return aDir + "/" + Utf8ToUrlName(UntitledName(nNumber));
}

sal_Int32 UntitledNumberOf(const OUString& rUrl)
{
    const OUString aScratch = ScratchDirectory();
    const OUString aPrefix = aScratch + u"/";
    if (aScratch.isEmpty() || !rUrl.startsWith(aPrefix))
        return -1;
    const OUString aName = UrlNameToUtf8(rUrl);
    if (!aName.startsWith(u"New "))
        return -1;
    const OUString aDigits = aName.copy(4);
    // An OUString is not a range; and a scratch file called "New notes" is not
    // an untitled document, whatever it says.
    for (sal_Int32 i = 0; i < aDigits.getLength(); ++i)
    {
        const sal_Unicode c = aDigits[i];
        if (c < u'0' || c > u'9')
            return -1;
    }
    return aDigits.toInt32();
}

bool IsUntitledUrl(const OUString& rUrl) { return UntitledNumberOf(rUrl) > 0; }

bool EnsureScratchFile(const OUString& rUrl)
{
    if (rUrl.isEmpty() || Exists(rUrl))
        return !rUrl.isEmpty();
    CreateDirectoryOf(rUrl);
    osl::File aFile(rUrl);
    // Empty, and openable: what the document manager reads is nothing, and the
    // document is clean until the user types something.
    return aFile.open(osl_File_OpenFlag_Write | osl_File_OpenFlag_Create | osl_File_OpenFlag_NoExcl)
           == osl::FileBase::E_None;
}

OUString NewSnapshotUrl(const OUString& rDisplayName)
{
    const OUString aDir = BackupDirectory();
    if (aDir.isEmpty())
        return {};
    if (!Exists(aDir))
        osl::Directory::createPath(aDir);

    // The naming we follow, which says what a stray file in that directory is
    // even after the session that made it is gone: the name the user knows,
    // then when the snapshot was made.
    OUString aBase = rDisplayName;
    const sal_Int32 nSlash = aBase.lastIndexOf('/');
    if (nSlash != -1)
        aBase = aBase.copy(nSlash + 1);
    // the file name of a snapshot is ours, and a path separator in the name the
    // tab shows would turn it into directories that are not there
    aBase = aBase.replaceAll(u"/"_ustr, u"_"_ustr);
    if (aBase.isEmpty())
        aBase = u"document"_ustr;

    const sal_Int64 nSeconds = static_cast<sal_Int64>(std::time(nullptr));
    for (sal_Int32 nTry = 0; nTry < 100; ++nTry)
    {
        const OUString aName = aBase + u"@" + OUString::number(nSeconds)
                               + (nTry == 0 ? OUString() : u"-" + OUString::number(nTry));
        OUString aUrl = aDir + "/" + Utf8ToUrlName(aName);
        if (aUrl.getLength() > 255)
            aUrl = aDir + "/snapshot@" + OUString::number(nSeconds)
                   + (nTry == 0 ? OUString() : u"-" + OUString::number(nTry));
        if (!Exists(aUrl))
            return aUrl;
    }
    return {};
}

bool WriteTextFile(const OUString& rUrl, const OUString& rText, const OUString& rEncoding)
{
    if (rUrl.isEmpty())
        return false;
    // The table the documents are read with, so that a file opened as CP1251 can be
    // written back as CP1251 instead of being changed by being saved.  An empty
    // name -- every snapshot and every scratch file -- is UTF-8, which is what those
    // two have always been and why a snapshot needs nothing of the encoding it was
    // taken of.
    const OString aBytes
        = codeservices::EncodeText(rText, codeservices::TextEncodingOfName(rEncoding));

    CreateDirectoryOf(rUrl);
    osl::File aFile(rUrl);
    // Create alone means "must not exist yet"; NoExcl opens the file that is
    // already there and Trunc drops what was in it -- the same trio
    // DocumentManager's own documents save with.
    if (aFile.open(osl_File_OpenFlag_Write | osl_File_OpenFlag_Create | osl_File_OpenFlag_NoExcl
                   | osl_File_OpenFlag_Trunc)
        != osl::FileBase::E_None)
        return false;
    sal_uInt64 nWritten = 0;
    const osl::FileBase::RC eRC = aFile.write(aBytes.getStr(), aBytes.getLength(), nWritten);
    aFile.close();
    return eRC == osl::FileBase::E_None
           && nWritten == static_cast<sal_uInt64>(aBytes.getLength());
}

bool WriteTextFile(const OUString& rUrl, const OUString& rText)
{
    return WriteTextFile(rUrl, rText, OUString());
}

bool ReadTextFile(const OUString& rUrl, OUString& rText, const OUString& rEncoding)
{
    rText.clear();
    if (rUrl.isEmpty())
        return false;
    osl::File aFile(rUrl);
    if (aFile.open(osl_File_OpenFlag_Read) != osl::FileBase::E_None)
        return false;
    OStringBuffer aBytes;
    char aBuffer[16384];
    sal_uInt64 nRead = 0;
    osl::FileBase::RC eRC;
    while ((eRC = aFile.read(aBuffer, sizeof aBuffer, nRead)) == osl::FileBase::E_None && nRead)
        aBytes.append(aBuffer, static_cast<sal_Int32>(nRead));
    aFile.close();
    if (eRC != osl::FileBase::E_None)
        return false;
    // Whether the bytes really are this encoding is the document's question to
    // answer, not this one's: what a caller asks here is whether the file could be
    // read at all.
    codeservices::DecodeBytes(aBytes.makeStringAndClear(),
                              codeservices::TextEncodingOfName(rEncoding), rText);
    return true;
}

bool ReadTextFile(const OUString& rUrl, OUString& rText)
{
    return ReadTextFile(rUrl, rText, OUString());
}

void RemoveFile(const OUString& rUrl)
{
    if (!rUrl.isEmpty())
        osl::File::remove(rUrl);
}

bool RenameFile(const OUString& rFrom, const OUString& rTo)
{
    if (rFrom.isEmpty() || rTo.isEmpty() || rFrom == rTo)
        return false;
    // Asked before the move rather than left to it: on POSIX the move is a rename(2),
    // which replaces whatever stands at the destination, and overwriting a file the
    // user never named is not what giving a tab a new name means.
    osl::DirectoryItem aTaken;
    if (osl::DirectoryItem::get(rTo, aTaken) == osl::FileBase::E_None)
        return false;
    return osl::File::move(rFrom, rTo) == osl::File::E_None;
}

sal_uInt64 ModifiedOf(const OUString& rUrl)
{
    osl::DirectoryItem aItem;
    osl::FileStatus aStatus(osl_FileStatus_Mask_ModifyTime);
    if (rUrl.isEmpty() || osl::DirectoryItem::get(rUrl, aItem) != osl::FileBase::E_None
        || aItem.getFileStatus(aStatus) != osl::FileBase::E_None)
        return 0;
    const TimeValue aTime = aStatus.getModifyTime();
    return static_cast<sal_uInt64>(aTime.Seconds) * 1000000000 + aTime.Nanosec;
}

bool LoadSession(SessionState& rSession)
{
    const OUString aUrl = SessionUrl();
    if (aUrl.isEmpty())
        return false;
    osl::File aFile(aUrl);
    if (aFile.open(osl_File_OpenFlag_Read) != osl::FileBase::E_None)
        return false;
    OStringBuffer aBytes;
    char aBuffer[4096];
    sal_uInt64 nRead = 0;
    while (aFile.read(aBuffer, sizeof aBuffer, nRead) == osl::FileBase::E_None && nRead)
        aBytes.append(aBuffer, static_cast<sal_Int32>(nRead));
    aFile.close();

    try
    {
        pt::ptree aTree;
        std::istringstream aStream(aBytes.makeStringAndClear().getStr());
        pt::read_json(aStream, aTree);
        if (aTree.get<std::string>("format", "") != SessionFormat
            || aTree.get<std::string>("version", "") != FormatVersion)
            return false;

        rSession.aTabs.clear();
        rSession.aCurrentUrl = GetText(aTree, "current", OUString());
        if (auto aTabs = aTree.get_child_optional("tabs"))
            for (const auto& rEntry : *aTabs)
            {
                const pt::ptree& rTab = rEntry.second;
                TabState aTab;
                aTab.aUrl = GetText(rTab, "url", OUString());
                if (aTab.aUrl.isEmpty())
                    continue;
                aTab.aLabel = GetText(rTab, "label", aTab.aUrl);
                aTab.bUntitled = rTab.get("untitled", false);
                aTab.aSnapshot = GetText(rTab, "snapshot", OUString());
                aTab.nDiskModified = rTab.get("diskModified", sal_uInt64(0));
                aTab.nLine = std::max(0, rTab.get("line", 0));
                aTab.nColumn = std::max(0, rTab.get("column", 0));
                aTab.nTop = std::max(0, rTab.get("top", 0));
                aTab.nLeft = std::max(0, rTab.get("left", 0));
                aTab.nZoom = std::clamp<int>(rTab.get("zoom", 100), 20, 400);
                // A session file is something a user can open in an editor, so the
                // two names are checked rather than trusted: an encoding nothing
                // knows would make the tab read its file as UTF-8 behind their back
                // and then claim it had something to save.
                const OUString aEncoding = GetText(rTab, "encoding", OUString());
                if (codeservices::IsTextEncodingName(aEncoding))
                    aTab.aEncoding = aEncoding;
                aTab.aMimeType = GetText(rTab, "mime", OUString());
                rSession.aTabs.push_back(std::move(aTab));
            }
        return true;
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("scribe", "unreadable session " << aUrl << ": " << rException.what());
        return false;
    }
}

void SaveSession(const SessionState& rSession)
{
    const OUString aUrl = SessionUrl();
    if (aUrl.isEmpty())
        return;
    // nothing open is the same as no session at all, and says so by not leaving
    // a file that would open one tab of nothing next time
    if (rSession.aTabs.empty())
    {
        DropSession();
        return;
    }

    pt::ptree aTree;
    aTree.put("format", SessionFormat);
    aTree.put("version", FormatVersion);
    aTree.put("current", Utf8(rSession.aCurrentUrl));
    pt::ptree aTabs;
    for (const TabState& rTab : rSession.aTabs)
    {
        pt::ptree aEntry;
        aEntry.put("url", Utf8(rTab.aUrl));
        aEntry.put("label", Utf8(rTab.aLabel));
        aEntry.put("untitled", rTab.bUntitled);
        aEntry.put("snapshot", Utf8(rTab.aSnapshot));
        aEntry.put("diskModified", rTab.nDiskModified);
        aEntry.put("line", rTab.nLine);
        aEntry.put("column", rTab.nColumn);
        aEntry.put("top", rTab.nTop);
        aEntry.put("left", rTab.nLeft);
        aEntry.put("zoom", rTab.nZoom);
        // What the tab is, rather than what it holds: an empty mime is the choice
        // of nothing ("let the file's name decide"), and an empty encoding is the
        // same question again next time.
        aEntry.put("encoding", Utf8(rTab.aEncoding));
        aEntry.put("mime", Utf8(rTab.aMimeType));
        aTabs.push_back({ "", aEntry });
    }
    aTree.put_child("tabs", aTabs);

    std::ostringstream aStream;
    pt::write_json(aStream, aTree);
    // beside the file and moved over it: a crash halfway through a write leaves
    // the previous session readable rather than a half-written one
    const OUString aTemp = aUrl + ".tmp";
    if (!WriteTextFile(aTemp, OUString::fromUtf8(aStream.str().c_str())))
        return;
    if (osl::File::move(aTemp, aUrl) != osl::FileBase::E_None)
    {
        SAL_WARN("scribe", "cannot write " << aUrl);
        osl::File::remove(aTemp);
    }
}

void DropSession()
{
    const OUString aUrl = SessionUrl();
    if (!aUrl.isEmpty())
        osl::File::remove(aUrl);
}

bool LoadLaunchHistory(std::vector<OUString>& rCommands)
{
    const OUString aUrl = LaunchHistoryUrl();
    OUString aBytes;
    if (aUrl.isEmpty() || !ReadTextFile(aUrl, aBytes))
        return false;
    try
    {
        pt::ptree aTree;
        std::istringstream aStream(OUStringToOString(aBytes, RTL_TEXTENCODING_UTF8).getStr());
        pt::read_json(aStream, aTree);
        if (aTree.get<std::string>("format", "") != LaunchFormat
            || aTree.get<std::string>("version", "") != FormatVersion)
            return false;

        rCommands.clear();
        if (auto aList = aTree.get_child_optional("commands"))
            for (const auto& rEntry : *aList)
            {
                if (rCommands.size() >= static_cast<size_t>(LaunchHistorySize))
                    break;
                const OUString aCommand
                    = OUString::fromUtf8(rEntry.second.get<std::string>("", ""));
                if (aCommand.isEmpty())
                    continue;
                rCommands.push_back(aCommand);
            }
        return true;
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("scribe", "unreadable launch history " << aUrl << ": " << rException.what());
        return false;
    }
}

void SaveLaunchHistory(const std::vector<OUString>& rCommands)
{
    const OUString aUrl = LaunchHistoryUrl();
    if (aUrl.isEmpty())
        return;
    if (rCommands.empty())
    {
        osl::File::remove(aUrl);
        return;
    }

    pt::ptree aTree;
    aTree.put("format", LaunchFormat);
    aTree.put("version", FormatVersion);
    pt::ptree aList;
    for (const OUString& rCommand : rCommands)
        aList.push_back({ "", pt::ptree(Utf8(rCommand)) });
    aTree.put_child("commands", aList);

    std::ostringstream aStream;
    pt::write_json(aStream, aTree);
    // the same write-beside-and-move-over dance as a session, for the same reason:
    // a list is worth less than the list that was there before it
    const OUString aTemp = aUrl + ".tmp";
    if (!WriteTextFile(aTemp, OUString::fromUtf8(aStream.str().c_str())))
        return;
    if (osl::File::move(aTemp, aUrl) != osl::FileBase::E_None)
    {
        SAL_WARN("scribe", "cannot write " << aUrl);
        osl::File::remove(aTemp);
    }
}

bool LoadRecentFiles(std::vector<OUString>& rFiles)
{
    const OUString aUrl = RecentFilesUrl();
    OUString aBytes;
    if (aUrl.isEmpty() || !ReadTextFile(aUrl, aBytes))
        return false;
    try
    {
        pt::ptree aTree;
        std::istringstream aStream(OUStringToOString(aBytes, RTL_TEXTENCODING_UTF8).getStr());
        pt::read_json(aStream, aTree);
        if (aTree.get<std::string>("format", "") != RecentFilesFormat
            || aTree.get<std::string>("version", "") != FormatVersion)
            return false;

        rFiles.clear();
        if (auto aList = aTree.get_child_optional("files"))
            for (const auto& rEntry : *aList)
            {
                if (rFiles.size() >= static_cast<size_t>(RecentFilesSize))
                    break;
                const OUString aFile
                    = OUString::fromUtf8(rEntry.second.get<std::string>("", ""));
                if (!aFile.isEmpty())
                    rFiles.push_back(aFile);
            }
        return true;
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("scribe", "unreadable recent files " << aUrl << ": " << rException.what());
        return false;
    }
}

void SaveRecentFiles(const std::vector<OUString>& rFiles)
{
    const OUString aUrl = RecentFilesUrl();
    if (aUrl.isEmpty())
        return;
    if (rFiles.empty())
    {
        osl::File::remove(aUrl);
        return;
    }

    pt::ptree aTree;
    aTree.put("format", RecentFilesFormat);
    aTree.put("version", FormatVersion);
    pt::ptree aList;
    for (const OUString& rFile : rFiles)
        aList.push_back({ "", pt::ptree(Utf8(rFile)) });
    aTree.put_child("files", aList);

    std::ostringstream aStream;
    pt::write_json(aStream, aTree);
    // Beside the file and moved over it, like a session and the launch history:
    // a crash halfway through writing leaves the previous list readable.
    const OUString aTemp = aUrl + ".tmp";
    if (!WriteTextFile(aTemp, OUString::fromUtf8(aStream.str().c_str())))
        return;
    if (osl::File::move(aTemp, aUrl) != osl::FileBase::E_None)
    {
        SAL_WARN("scribe", "cannot write " << aUrl);
        osl::File::remove(aTemp);
    }
}

void NoteRecentFile(const OUString& rUrl)
{
    if (rUrl.isEmpty() || IsUntitledUrl(rUrl))
        return;

    std::vector<OUString> aFiles;
    LoadRecentFiles(aFiles);
    std::erase_if(aFiles, [&](const OUString& rEntry) { return rEntry == rUrl; });
    aFiles.insert(aFiles.begin(), rUrl);
    if (aFiles.size() > static_cast<size_t>(RecentFilesSize))
        aFiles.resize(static_cast<size_t>(RecentFilesSize));
    SaveRecentFiles(aFiles);
}

void RemoveRecentFile(const OUString& rUrl)
{
    if (rUrl.isEmpty())
        return;

    std::vector<OUString> aFiles;
    if (!LoadRecentFiles(aFiles))
        return;
    if (std::erase_if(aFiles, [&](const OUString& rEntry) { return rEntry == rUrl; }) > 0)
        SaveRecentFiles(aFiles);
}

void ClearRecentFiles()
{
    SaveRecentFiles({});
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
