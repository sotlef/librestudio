/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "settings.hxx"

#include <osl/detail/file.h>
#include <osl/file.hxx>
#include <osl/process.h>
#include <rtl/character.hxx>
#include <rtl/bootstrap.hxx>
#include <rtl/strbuf.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>
#include <vcl/svapp.hxx>
#include <vcl/syswin.hxx>
#include <vcl/weld/Window.hxx>
#include <vcl/windowstate.hxx>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <algorithm>
#include <sstream>

namespace code
{
namespace
{
namespace pt = boost::property_tree;

constexpr char BehaviorFormat[] = "librestudio-code-settings";
constexpr char VisualFormat[] = "librestudio-code-visual-settings";
constexpr char FormatVersion[] = "1";

/// The application that is running, from its own file name ("code", "scribe").
/// The editor of codeedit is shared by both of them, and each keeps its own
/// choices -- the font Scribe was set to is not a choice anybody made for the
/// IDE -- so the directory they are kept in is named after the program, not
/// after the module that drew the settings.  "code" for a program whose name
/// cannot be read, which is where the settings of the IDE have always been.
OUString ApplicationName()
{
    // osl hands out a fresh reference, which the OUString below takes over.
    rtl_uString* pPath = nullptr;
    const oslProcessError eError = osl_getExecutableFile(&pPath);
    if (eError != osl_Process_E_None || !pPath)
    {
        if (pPath)
            rtl_uString_release(pPath);
        return u"code"_ustr;
    }
    const OUString aPath(pPath);
    sal_Int32 nSlash = aPath.lastIndexOf('/');
    const sal_Int32 nBackslash = aPath.lastIndexOf('\\');
    if (nBackslash > nSlash)
        nSlash = nBackslash;
    OUString aName = aPath.copy(nSlash + 1);
    if (aName.endsWithIgnoreAsciiCase(u".exe"))
        aName = aName.copy(0, aName.getLength() - 4);
    return aName.isEmpty() ? u"code"_ustr : aName;
}

OUString ProfileDirectory()
{
    OUString aProfile;
    if (!rtl::Bootstrap::get(u"UserInstallation"_ustr, aProfile) || aProfile.isEmpty())
        return {};
    while (aProfile.getLength() > 1 && aProfile.endsWith("/"))
        aProfile = aProfile.copy(0, aProfile.getLength() - 1);
    return aProfile + "/" + ApplicationName();
}

/// The toolkit's short id for the file name: "gtk3", "qt6", of names such as
/// "qt6 (raster+xcb)".
OUString ToolkitId()
{
    OUString aName = Application::GetToolkitName();
    sal_Int32 n = 0;
    while (n < aName.getLength() && (rtl::isAsciiAlphanumeric(aName[n]) || aName[n] == '_'))
        ++n;
    aName = aName.copy(0, n).toAsciiLowerCase();
    return aName.isEmpty() ? u"default"_ustr : aName;
}

OUString BehaviorUrl()
{
    const OUString aDir = ProfileDirectory();
    return aDir.isEmpty() ? OUString() : aDir + "/settings.json";
}

OUString VisualUrl()
{
    const OUString aDir = ProfileDirectory();
    return aDir.isEmpty() ? OUString() : aDir + "/visual-" + ToolkitId() + ".json";
}

OUString WindowsUrl()
{
    const OUString aDir = ProfileDirectory();
    return aDir.isEmpty() ? OUString() : aDir + "/windows-" + ToolkitId() + ".json";
}

constexpr char WindowsFormat[] = "librestudio-code-window-settings";
constexpr char SessionFormat[] = "librestudio-code-session";

/// The file of a project's session: next to the project's own configuration, in
/// the .librestudio directory of the project, as <name>.user.json -- a user's
/// file, as the .user of Visual Studio is, so it goes with the project when it is
/// moved and is not shared when the project is.
OUString SessionUrl(const OUString& rProjectUrl)
{
    OUString aUrl = rProjectUrl;
    while (aUrl.getLength() > 1 && aUrl.endsWith("/") && !aUrl.endsWith(":///"))
        aUrl = aUrl.copy(0, aUrl.getLength() - 1);
    if (aUrl.isEmpty())
        return {};
    // a file project lives in its directory, a folder project is the directory
    osl::DirectoryItem aItem;
    osl::FileStatus aStatus(osl_FileStatus_Mask_Type);
    OUString aDirectory = aUrl;
    if (osl::DirectoryItem::get(aUrl, aItem) == osl::FileBase::E_None
        && aItem.getFileStatus(aStatus) == osl::FileBase::E_None
        && aStatus.getFileType() != osl::FileStatus::Directory)
        aDirectory = aUrl.copy(0, aUrl.lastIndexOf('/'));
    return aDirectory + "/.librestudio/" + aUrl.copy(aUrl.lastIndexOf('/') + 1) + ".user.json";
}

/// What is in .librestudio of a user's goes into no repository: said once, in the
/// directory itself, when there is no word on it yet.
void KeepUserFilesOutOfRepositories(const OUString& rSessionUrl)
{
    const OUString aIgnore = rSessionUrl.copy(0, rSessionUrl.lastIndexOf('/')) + "/.gitignore";
    osl::File aFile(aIgnore);
    if (aFile.open(osl_File_OpenFlag_Read) == osl::FileBase::E_None)
        return; // somebody's own
    osl::File aNew(aIgnore);
    if (aNew.open(osl_File_OpenFlag_Write | osl_File_OpenFlag_Create) != osl::FileBase::E_None)
        return;
    static constexpr char aText[] = "# the user's own state: tabs, carets, window positions\n*.user.json\n";
    sal_uInt64 nWritten = 0;
    aNew.write(aText, sizeof aText - 1, nWritten);
}

/// a window's size must be usable, whatever the file says
constexpr sal_Int32 MinWidth = 200;
constexpr sal_Int32 MinHeight = 120;

bool Usable(const WindowGeometry& rGeometry)
{
    return rGeometry.nWidth >= MinWidth && rGeometry.nHeight >= MinHeight;
}

/// at least a corner of the title bar is on a screen the user has now
bool OnAScreen(const WindowGeometry& rGeometry)
{
    for (unsigned int i = 0; i < Application::GetScreenCount(); ++i)
    {
        const auto aScreen = Application::GetScreenPosSizePixel(i);
        const sal_Int32 nLeft = rGeometry.nX + 32;
        const sal_Int32 nRight = rGeometry.nX + rGeometry.nWidth - 32;
        if (nRight > aScreen.Left() && nLeft < aScreen.Right() && rGeometry.nY >= aScreen.Top() - 8
            && rGeometry.nY < aScreen.Bottom() - 32)
            return true;
    }
    return false;
}

/// false when there is no readable file with this format
bool Read(const OUString& rUrl, const char* pFormat, pt::ptree& rTree)
{
    if (rUrl.isEmpty())
        return false;
    osl::File aFile(rUrl);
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
        std::istringstream aStream(aBytes.makeStringAndClear().getStr());
        pt::read_json(aStream, rTree);
        return rTree.get<std::string>("format", "") == pFormat
               && rTree.get<std::string>("version", "") == FormatVersion;
    }
    catch (const std::exception& rException)
    {
        // a damaged file is the defaults, not a reason not to start
        SAL_WARN("code", "unreadable settings " << rUrl << ": " << rException.what());
        return false;
    }
}

/// written beside the file and moved over it, so a crash leaves the old one
void Write(const OUString& rUrl, const char* pFormat, pt::ptree& rTree)
{
    if (rUrl.isEmpty())
        return;
    rTree.put("format", pFormat);
    rTree.put("version", FormatVersion);
    std::ostringstream aStream;
    pt::write_json(aStream, rTree);
    const std::string aText = aStream.str();

    osl::Directory::createPath(rUrl.copy(0, rUrl.lastIndexOf('/')));
    const OUString aTemp = rUrl + ".tmp";
    osl::File aFile(aTemp);
    if (aFile.open(osl_File_OpenFlag_Write | osl_File_OpenFlag_Create | osl_File_OpenFlag_NoExcl
                   | osl_File_OpenFlag_Trunc)
        != osl::FileBase::E_None)
    {
        SAL_WARN("code", "cannot write " << aTemp);
        return;
    }
    sal_uInt64 nWritten = 0;
    const auto eWrite = aFile.write(aText.data(), aText.size(), nWritten);
    aFile.close();
    if (eWrite != osl::FileBase::E_None || nWritten != aText.size()
        || osl::File::move(aTemp, rUrl) != osl::FileBase::E_None)
    {
        SAL_WARN("code", "cannot write " << rUrl);
        osl::File::remove(aTemp);
    }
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

std::vector<OUString> GetList(const pt::ptree& rTree, const char* pKey)
{
    std::vector<OUString> aList;
    if (auto aChild = rTree.get_child_optional(pKey))
        for (const auto& rEntry : *aChild)
            aList.push_back(OUString::fromUtf8(rEntry.second.get_value<std::string>()));
    return aList;
}

void PutList(pt::ptree& rTree, const char* pKey, const std::vector<OUString>& rList)
{
    pt::ptree aList;
    for (const OUString& rEntry : rList)
        aList.push_back({ "", pt::ptree(Utf8(rEntry)) });
    rTree.put_child(pKey, aList);
}
}

namespace Settings
{
BehaviorSettings GetBehavior()
{
    BehaviorSettings aSettings;
    pt::ptree aTree;
    if (!Read(BehaviorUrl(), BehaviorFormat, aTree))
        return aSettings;
    try
    {
        aSettings.nTabWidth
            = std::clamp<sal_Int32>(aTree.get("editor.tabWidth", aSettings.nTabWidth), 1, 16);
        aSettings.bInsertSpaces = aTree.get("editor.insertSpaces", aSettings.bInsertSpaces);
        aSettings.bAutoIndent = aTree.get("editor.autoIndent", aSettings.bAutoIndent);
        aSettings.bIndentAfterBrace
            = aTree.get("editor.indentAfterBrace", aSettings.bIndentAfterBrace);

        aSettings.nOnStartup = std::clamp<sal_Int32>(
            aTree.get("environment.onStartup", aSettings.nOnStartup), BehaviorSettings::StartWindow,
            BehaviorSettings::EmptyEnvironment);
        aSettings.nRecentProjects
            = std::clamp<sal_Int32>(aTree.get("environment.recentProjects", aSettings.nRecentProjects), 1, 30);
        aSettings.bSaveBeforeBuild = aTree.get("projects.saveBeforeBuild", aSettings.bSaveBeforeBuild);
        aSettings.bConfirmDiscard = aTree.get("sourceControl.confirmDiscard", aSettings.bConfirmDiscard);

        aSettings.aFindLookIn = GetText(aTree, "find.lookIn", aSettings.aFindLookIn);
        aSettings.aFindFileTypes = GetText(aTree, "find.fileTypes", aSettings.aFindFileTypes);
        aSettings.bFindMatchCase = aTree.get("find.matchCase", aSettings.bFindMatchCase);
        aSettings.bFindWholeWord = aTree.get("find.matchWholeWord", aSettings.bFindWholeWord);
        aSettings.bFindRegex = aTree.get("find.useRegex", aSettings.bFindRegex);
        aSettings.nFindMode = std::clamp<sal_Int32>(
            aTree.get("find.mode", aSettings.bFindRegex ? sal_Int32(BehaviorSettings::FindRegex)
                                                        : sal_Int32(BehaviorSettings::FindNormal)),
            BehaviorSettings::FindNormal, BehaviorSettings::FindRegex);
        aSettings.bFindBackward = aTree.get("find.backward", aSettings.bFindBackward);
        aSettings.bFindWrapAround = aTree.get("find.wrapAround", aSettings.bFindWrapAround);
        aSettings.bFindPreserveCase = aTree.get("find.preserveCase", aSettings.bFindPreserveCase);
        aSettings.bFindExternal = aTree.get("find.includeExternal", aSettings.bFindExternal);
        aSettings.bFindMisc = aTree.get("find.includeMisc", aSettings.bFindMisc);
        aSettings.bFindSubfolders = aTree.get("find.includeSubfolders", aSettings.bFindSubfolders);
        aSettings.nFindSelection = aTree.get("find.selectionScope", aSettings.nFindSelection);
        aSettings.aFindHistory = GetList(aTree, "find.findHistory");
        aSettings.aReplaceHistory = GetList(aTree, "find.replaceHistory");
        aSettings.aFileTypesHistory = GetList(aTree, "find.fileTypesHistory");
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("code", "bad value in the settings: " << rException.what());
        return BehaviorSettings();
    }
    return aSettings;
}

void SetBehavior(const BehaviorSettings& rSettings)
{
    pt::ptree aTree;
    aTree.put("editor.tabWidth", rSettings.nTabWidth);
    aTree.put("editor.insertSpaces", rSettings.bInsertSpaces);
    aTree.put("editor.autoIndent", rSettings.bAutoIndent);
    aTree.put("editor.indentAfterBrace", rSettings.bIndentAfterBrace);

    aTree.put("environment.onStartup", rSettings.nOnStartup);
    aTree.put("environment.recentProjects", rSettings.nRecentProjects);
    aTree.put("projects.saveBeforeBuild", rSettings.bSaveBeforeBuild);
    aTree.put("sourceControl.confirmDiscard", rSettings.bConfirmDiscard);

    aTree.put("find.lookIn", Utf8(rSettings.aFindLookIn));
    aTree.put("find.fileTypes", Utf8(rSettings.aFindFileTypes));
    aTree.put("find.matchCase", rSettings.bFindMatchCase);
    aTree.put("find.matchWholeWord", rSettings.bFindWholeWord);
    aTree.put("find.useRegex", rSettings.bFindRegex);
    aTree.put("find.mode", rSettings.nFindMode);
    aTree.put("find.backward", rSettings.bFindBackward);
    aTree.put("find.wrapAround", rSettings.bFindWrapAround);
    aTree.put("find.preserveCase", rSettings.bFindPreserveCase);
    aTree.put("find.includeExternal", rSettings.bFindExternal);
    aTree.put("find.includeMisc", rSettings.bFindMisc);
    aTree.put("find.includeSubfolders", rSettings.bFindSubfolders);
    aTree.put("find.selectionScope", rSettings.nFindSelection);
    PutList(aTree, "find.findHistory", rSettings.aFindHistory);
    PutList(aTree, "find.replaceHistory", rSettings.aReplaceHistory);
    PutList(aTree, "find.fileTypesHistory", rSettings.aFileTypesHistory);
    Write(BehaviorUrl(), BehaviorFormat, aTree);
}

VisualSettings GetVisual()
{
    VisualSettings aSettings;
    pt::ptree aTree;
    if (!Read(VisualUrl(), VisualFormat, aTree))
        return aSettings;
    try
    {
        aSettings.aFontName = GetText(aTree, "editor.fontName", aSettings.aFontName);
        if (aSettings.aFontName.isEmpty())
            aSettings.aFontName = VisualSettings().aFontName;
        aSettings.nFontSize
            = std::clamp<sal_Int32>(aTree.get("editor.fontSize", aSettings.nFontSize), 0, 72);
        aSettings.bLineNumbers = aTree.get("editor.lineNumbers", aSettings.bLineNumbers);
        aSettings.nFoldGuides = std::clamp<sal_Int32>(
            aTree.get("editor.foldGuideStyle", aSettings.nFoldGuides),
            VisualSettings::FoldGuidesOff, VisualSettings::FoldGuidesUnderSymbol);
        aSettings.nCurrentLine = std::clamp<sal_Int32>(
            aTree.get("editor.currentLineHighlight", aSettings.nCurrentLine),
            VisualSettings::CurrentLineOff, VisualSettings::CurrentLineFill);
        aSettings.nDirtyIndicator = std::clamp<sal_Int32>(
            aTree.get("tabs.dirtyIndicator", aSettings.nDirtyIndicator), VisualSettings::Asterisk,
            VisualSettings::Dot);
        aSettings.bCaretBlink = aTree.get("editor.caretBlink", aSettings.bCaretBlink);
        aSettings.nCaretBlinkMs = std::clamp<sal_Int32>(
            aTree.get("editor.caretBlinkMs", aSettings.nCaretBlinkMs), 100, 2000);
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("code", "bad value in the visual settings: " << rException.what());
        return VisualSettings();
    }
    return aSettings;
}

void SetVisual(const VisualSettings& rSettings)
{
    pt::ptree aTree;
    aTree.put("editor.fontName", Utf8(rSettings.aFontName));
    aTree.put("editor.fontSize", rSettings.nFontSize);
    aTree.put("editor.lineNumbers", rSettings.bLineNumbers);
    aTree.put("editor.foldGuideStyle", rSettings.nFoldGuides);
    aTree.put("editor.currentLineHighlight", rSettings.nCurrentLine);
    aTree.put("tabs.dirtyIndicator", rSettings.nDirtyIndicator);
    aTree.put("editor.caretBlink", rSettings.bCaretBlink);
    aTree.put("editor.caretBlinkMs", rSettings.nCaretBlinkMs);
    Write(VisualUrl(), VisualFormat, aTree);
}

bool GetSession(const OUString& rProjectUrl, ProjectSession& rSession)
{
    pt::ptree aTree;
    if (!Read(SessionUrl(rProjectUrl), SessionFormat, aTree))
        return false;
    try
    {
        rSession.aCurrent = GetText(aTree, "current", OUString());
        rSession.aDocuments.clear();
        if (auto aDocuments = aTree.get_child_optional("documents"))
            for (const auto& rEntry : *aDocuments)
            {
                const pt::ptree& rDocument = rEntry.second;
                SessionDocument aDocument;
                aDocument.aUrl = GetText(rDocument, "url", OUString());
                if (aDocument.aUrl.isEmpty())
                    continue;
                aDocument.nCaretLine = std::max(0, rDocument.get("line", 0));
                aDocument.nCaretColumn = std::max(0, rDocument.get("column", 0));
                aDocument.nTopLine = std::max(0, rDocument.get("top", 0));
                aDocument.nLeftColumn = std::max(0, rDocument.get("left", 0));
                rSession.aDocuments.push_back(std::move(aDocument));
            }
        return true;
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("code", "bad value in the session: " << rException.what());
        return false;
    }
}

void SetSession(const OUString& rProjectUrl, const ProjectSession& rSession)
{
    pt::ptree aTree;
    aTree.put("project", Utf8(rProjectUrl));
    aTree.put("current", Utf8(rSession.aCurrent));
    pt::ptree aDocuments;
    for (const SessionDocument& rDocument : rSession.aDocuments)
    {
        pt::ptree aEntry;
        aEntry.put("url", Utf8(rDocument.aUrl));
        aEntry.put("line", rDocument.nCaretLine);
        aEntry.put("column", rDocument.nCaretColumn);
        aEntry.put("top", rDocument.nTopLine);
        aEntry.put("left", rDocument.nLeftColumn);
        aDocuments.push_back({ "", aEntry });
    }
    aTree.put_child("documents", aDocuments);
    const OUString aUrl = SessionUrl(rProjectUrl);
    if (aUrl.isEmpty())
        return;
    // an empty session is no file at all, and the directory is not made for it
    if (rSession.aDocuments.empty())
    {
        osl::File::remove(aUrl);
        return;
    }
    osl::Directory::createPath(aUrl.copy(0, aUrl.lastIndexOf('/')));
    KeepUserFilesOutOfRepositories(aUrl);
    Write(aUrl, SessionFormat, aTree);
}

bool GetWindowGeometry(const OUString& rId, WindowGeometry& rGeometry)
{
    pt::ptree aTree;
    if (!Read(WindowsUrl(), WindowsFormat, aTree))
        return false;
    const std::string aKey = "windows." + Utf8(rId);
    try
    {
        auto aWindow = aTree.get_child_optional(aKey);
        if (!aWindow)
            return false;
        rGeometry.nWidth = aWindow->get("width", 0);
        rGeometry.nHeight = aWindow->get("height", 0);
        rGeometry.bMaximized = aWindow->get("maximized", false);
        rGeometry.bHasPosition = aWindow->count("x") && aWindow->count("y");
        if (rGeometry.bHasPosition)
        {
            rGeometry.nX = aWindow->get("x", 0);
            rGeometry.nY = aWindow->get("y", 0);
        }
        return Usable(rGeometry);
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("code", "bad value in the window settings: " << rException.what());
        return false;
    }
}

void SetWindowGeometry(const OUString& rId, const WindowGeometry& rGeometry)
{
    // the other windows' entries stay
    pt::ptree aTree;
    if (!Read(WindowsUrl(), WindowsFormat, aTree))
        aTree = pt::ptree();
    pt::ptree aWindow;
    aWindow.put("width", rGeometry.nWidth);
    aWindow.put("height", rGeometry.nHeight);
    aWindow.put("maximized", rGeometry.bMaximized);
    if (rGeometry.bHasPosition)
    {
        aWindow.put("x", rGeometry.nX);
        aWindow.put("y", rGeometry.nY);
    }
    aTree.put_child("windows." + Utf8(rId), aWindow);
    Write(WindowsUrl(), WindowsFormat, aTree);
}

bool GetDockState(const OUString& rId, DockState& rState)
{
    pt::ptree aTree;
    if (!Read(WindowsUrl(), WindowsFormat, aTree))
        return false;
    auto aDock = aTree.get_child_optional("docks." + Utf8(rId));
    if (!aDock)
        return false;
    rState.bVisible = aDock->get("visible", true);
    rState.aData = GetText(*aDock, "data", OUString());
    return true;
}

void SetDockState(const OUString& rId, const DockState& rState)
{
    pt::ptree aTree;
    if (!Read(WindowsUrl(), WindowsFormat, aTree))
        aTree = pt::ptree();
    pt::ptree aDock;
    aDock.put("visible", rState.bVisible);
    aDock.put("data", Utf8(rState.aData));
    aTree.put_child("docks." + Utf8(rId), aDock);
    Write(WindowsUrl(), WindowsFormat, aTree);
}

void RestoreMainWindow(SystemWindow& rWindow, const OUString& rId)
{
    WindowGeometry aGeometry;
    if (!GetWindowGeometry(rId, aGeometry))
        return;
    vcl::WindowData aData;
    vcl::WindowDataMask nMask = vcl::WindowDataMask::Size | vcl::WindowDataMask::State;
    aData.setSize(Size(aGeometry.nWidth, aGeometry.nHeight));
    aData.setState(aGeometry.bMaximized ? vcl::WindowState::Maximized : vcl::WindowState::Normal);
    if (aGeometry.bHasPosition && OnAScreen(aGeometry))
    {
        aData.setPos(Point(aGeometry.nX, aGeometry.nY));
        nMask |= vcl::WindowDataMask::Pos;
    }
    aData.setMask(nMask);
    rWindow.SetWindowState(aData);
}

void SaveMainWindow(const SystemWindow& rWindow, const OUString& rId)
{
    const vcl::WindowData aData = rWindow.GetWindowState(vcl::WindowDataMask::All);
    WindowGeometry aGeometry;
    aGeometry.bMaximized = bool(aData.state() & vcl::WindowState::Maximized);
    aGeometry.nWidth = aData.width();
    aGeometry.nHeight = aData.height();
    aGeometry.bHasPosition = (aData.mask() & vcl::WindowDataMask::Pos) == vcl::WindowDataMask::Pos;
    aGeometry.nX = aData.x();
    aGeometry.nY = aData.y();
    if (Usable(aGeometry))
        SetWindowGeometry(rId, aGeometry);
}

void RestoreDialog(weld::Window& rDialog, const OUString& rId)
{
    WindowGeometry aGeometry;
    if (!rDialog.get_resizable() || !GetWindowGeometry(rId, aGeometry))
        return;
    vcl::WindowData aData;
    aData.setSize(Size(aGeometry.nWidth, aGeometry.nHeight));
    aData.setMask(vcl::WindowDataMask::Size);
    rDialog.set_window_state(aData);
}

void SaveDialog(weld::Window& rDialog, const OUString& rId)
{
    if (!rDialog.get_resizable())
        return;
    const vcl::WindowData aData = rDialog.get_window_state(vcl::WindowDataMask::Size);
    WindowGeometry aGeometry;
    aGeometry.nWidth = aData.width();
    aGeometry.nHeight = aData.height();
    if (Usable(aGeometry))
        SetWindowGeometry(rId, aGeometry);
}
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
