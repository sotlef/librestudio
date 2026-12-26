/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideservices_common.hxx"
#include "guideservices_project.hxx"

#include <com/sun/star/io/IOException.hpp>
#include <com/sun/star/uno/XComponentContext.hpp>
#include <cppuhelper/implbase.hxx>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <osl/file.hxx>
#include <rtl/strbuf.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace css = com::sun::star;
namespace uno = css::uno;
namespace io = css::io;
namespace nat = ::guide;

namespace guideservices
{
namespace
{
using nat::content::CharState;
using nat::content::ParsedRun;
using css::guide::GuideBlock;
using css::guide::GuideRun;
using nat::ParagraphStyle;
using nat::ListKind;

std::string ToUtf8(const OUString& rText)
{
    const OString aBytes = OUStringToOString(rText, RTL_TEXTENCODING_UTF8);
    return std::string(aBytes.getStr(), static_cast<size_t>(aBytes.getLength()));
}

OUString FromUtf8(const std::string& rText)
{
    return OStringToOUString(OString(rText.data(), static_cast<sal_Int32>(rText.size())),
                             RTL_TEXTENCODING_UTF8);
}

std::string TrimAscii(const std::string& rText)
{
    size_t nStart = 0;
    size_t nEnd = rText.size();
    while (nStart < nEnd && (rText[nStart] == ' ' || rText[nStart] == '\t' || rText[nStart] == '\r'
                             || rText[nStart] == '\n'))
        ++nStart;
    while (nEnd > nStart
           && (rText[nEnd - 1] == ' ' || rText[nEnd - 1] == '\t' || rText[nEnd - 1] == '\r'
               || rText[nEnd - 1] == '\n'))
        --nEnd;
    return rText.substr(nStart, nEnd - nStart);
}

std::filesystem::path PathFromUtf8(const std::string& rText)
{
    return std::filesystem::path(rText);
}

std::string PathToUtf8(const std::filesystem::path& rPath) { return rPath.string(); }

bool ReadFileBytes(const std::filesystem::path& rPath, std::string& rData)
{
    std::ifstream aFile(rPath, std::ios::binary);
    if (!aFile)
        return false;
    std::ostringstream aStream;
    aStream << aFile.rdbuf();
    if (aFile.bad())
        return false;
    rData = aStream.str();
    return true;
}

bool ReadFileText(const std::filesystem::path& rPath, std::string& rData)
{
    return ReadFileBytes(rPath, rData);
}

bool UrlToSystemPath(const OUString& rUrl, std::filesystem::path& rPath)
{
    OUString aSystemPath;
    if (rUrl.startsWith(u"file:"))
    {
        if (osl::FileBase::getSystemPathFromFileURL(rUrl, aSystemPath)
            != osl::FileBase::E_None)
            return false;
    }
    else if (rUrl.startsWith(u"/"))
        aSystemPath = rUrl;
    else
    {
        OUString aUrl;
        if (osl::FileBase::getFileURLFromSystemPath(rUrl, aUrl) != osl::FileBase::E_None
            || osl::FileBase::getSystemPathFromFileURL(aUrl, aSystemPath)
                   != osl::FileBase::E_None)
            return false;
    }
    rPath = PathFromUtf8(ToUtf8(aSystemPath));
    return !rPath.empty();
}

void ThrowIoError(const OUString& rMessage)
{
    io::IOException aException;
    aException.Message = rMessage;
    throw aException;
}

OUString ExpandProduct(OUString aText)
{
    aText = aText.replaceAll(u"%PRODUCTNAME"_ustr, u"LibreOffice"_ustr);
    aText = aText.replaceAll(u"$[officename]"_ustr, u"LibreOffice"_ustr);
    return aText;
}

OUString CollapseWhitespace(const OUString& rText)
{
    OUStringBuffer aOut;
    bool bLastSpace = true;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        sal_Unicode c = rText[i];
        if (c == u' ' || c == u'\t' || c == u'\n' || c == u'\r')
            c = u' ';
        if (c == u' ')
        {
            if (!bLastSpace)
            {
                aOut.append(c);
                bLastSpace = true;
            }
        }
        else
        {
            aOut.append(c);
            bLastSpace = false;
        }
    }
    return aOut.makeStringAndClear().trim();
}

std::string GetAttr(xmlNode* pNode, const char* pName)
{
    if (!pNode)
        return {};
    xmlChar* pValue = xmlGetProp(pNode, BAD_CAST pName);
    if (!pValue)
        return {};
    std::string aValue(reinterpret_cast<const char*>(pValue));
    xmlFree(pValue);
    return aValue;
}

std::string NodeName(xmlNode* pNode)
{
    if (!pNode || pNode->type != XML_ELEMENT_NODE || !pNode->name)
        return {};
    return std::string(reinterpret_cast<const char*>(pNode->name));
}

std::string NodeContentRaw(xmlNode* pNode)
{
    if (!pNode)
        return {};
    xmlChar* pContent = xmlNodeGetContent(pNode);
    if (!pContent)
        return {};
    std::string aContent(reinterpret_cast<const char*>(pContent));
    xmlFree(pContent);
    return aContent;
}

OUString NodeContentText(xmlNode* pNode)
{
    return CollapseWhitespace(ExpandProduct(FromUtf8(NodeContentRaw(pNode))));
}

struct XmlDocDeleter
{
    void operator()(xmlDoc* pDoc) const
    {
        if (pDoc)
            xmlFreeDoc(pDoc);
    }
};
using XmlDocPtr = std::unique_ptr<xmlDoc, XmlDocDeleter>;

XmlDocPtr LoadXml(const std::filesystem::path& rPath)
{
    return XmlDocPtr(xmlReadFile(rPath.string().c_str(), nullptr,
                                 XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING
                                     | XML_PARSE_COMPACT));
}

xmlNode* FindChildElement(xmlNode* pParent, const char* pName)
{
    if (!pParent)
        return nullptr;
    for (xmlNode* pChild = pParent->children; pChild; pChild = pChild->next)
        if (pChild->type == XML_ELEMENT_NODE && NodeName(pChild) == pName)
            return pChild;
    return nullptr;
}

xmlNode* FindDescendantElement(xmlNode* pNode, const char* pName)
{
    if (!pNode)
        return nullptr;
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
    {
        if (pChild->type == XML_ELEMENT_NODE)
        {
            if (NodeName(pChild) == pName)
                return pChild;
            if (xmlNode* pFound = FindDescendantElement(pChild, pName))
                return pFound;
        }
    }
    return nullptr;
}

bool IsSkippedTextElement(const std::string& rName)
{
    return rName == "comment" || rName == "bookmark" || rName == "bookmark_value"
           || rName == "meta" || rName == "history";
}

void AppendPlainText(xmlNode* pNode, OUString& rOut, bool& rLastSpace, bool bInsideAlt = false)
{
    if (!pNode)
        return;
    if (pNode->type == XML_TEXT_NODE || pNode->type == XML_CDATA_SECTION_NODE)
    {
        const OUString aText = ExpandProduct(
            FromUtf8(pNode->content ? reinterpret_cast<const char*>(pNode->content) : ""));
        for (sal_Int32 i = 0; i < aText.getLength(); ++i)
        {
            sal_Unicode c = aText[i];
            if (c == u' ' || c == u'\t' || c == u'\n' || c == u'\r')
                c = u' ';
            if (c == u' ')
            {
                if (!rLastSpace)
                {
                    rOut += u" "_ustr;
                    rLastSpace = true;
                }
            }
            else
            {
                rOut += OUString(c);
                rLastSpace = false;
            }
        }
        return;
    }
    if (pNode->type != XML_ELEMENT_NODE)
        return;
    const std::string aName = NodeName(pNode);
    if (aName == "comment" || aName == "bookmark" || aName == "bookmark_value"
        || aName == "meta" || aName == "history")
        return;
    if (aName == "alt" && !bInsideAlt)
        return;
    if (aName == "image")
    {
        if (xmlNode* pAlt = FindChildElement(pNode, "alt"))
            AppendPlainText(pAlt, rOut, rLastSpace, true);
        return;
    }
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        AppendPlainText(pChild, rOut, rLastSpace, bInsideAlt);
}

OUString PlainText(xmlNode* pNode)
{
    OUString aText;
    bool bLastSpace = true;
    AppendPlainText(pNode, aText, bLastSpace);
    return aText.trim();
}

std::string NormalizeXhpKey(const std::string& rRaw)
{
    std::string aPath = TrimAscii(rRaw);
    std::replace(aPath.begin(), aPath.end(), '\\', '/');
    if (aPath.rfind("./", 0) == 0)
        aPath = aPath.substr(2);
    const size_t nText = aPath.find("text/");
    if (nText != std::string::npos)
        aPath = aPath.substr(nText);
    else
    {
        while (!aPath.empty() && aPath.front() == '/')
            aPath.erase(aPath.begin());
    }
    return aPath;
}

std::string ModuleFromKey(const std::string& rKey)
{
    if (rKey.rfind("text/", 0) != 0)
        return "shared";
    const size_t nStart = 5;
    const size_t nSlash = rKey.find('/', nStart);
    if (nSlash == std::string::npos || nSlash == nStart)
        return "shared";
    return rKey.substr(nStart, nSlash - nStart);
}

std::string ModuleApplication(const std::string& rModule)
{
    if (rModule == "sbasic")
        return "BASIC";
    if (rModule == "scalc")
        return "CALC";
    if (rModule == "schart")
        return "CHART";
    if (rModule == "sdatabase")
        return "BASE";
    if (rModule == "sdraw")
        return "DRAW";
    if (rModule == "simpress")
        return "IMPRESS";
    if (rModule == "smath")
        return "MATH";
    if (rModule == "swriter")
        return "WRITER";
    return {};
}

OUString ModuleDisplayTitle(const std::string& rModule)
{
    if (rModule == "sbasic")
        return u"Macros and Scripting"_ustr;
    if (rModule == "scalc")
        return u"Spreadsheets (Calc)"_ustr;
    if (rModule == "schart")
        return u"Charts and Diagrams"_ustr;
    if (rModule == "sdatabase")
        return u"Database Functionality (Base)"_ustr;
    if (rModule == "sdraw")
        return u"Drawings (Draw)"_ustr;
    if (rModule == "simpress")
        return u"Presentations (Impress)"_ustr;
    if (rModule == "smath")
        return u"Formulas (Math)"_ustr;
    if (rModule == "swriter")
        return u"Text Documents (Writer)"_ustr;
    if (rModule == "shared")
        return u"Shared Help"_ustr;
    return FromUtf8(rModule);
}

struct TreeItem
{
    bool bFolder = false;
    OUString aTitle;
    std::string aTopicKey;
    std::vector<TreeItem> aChildren;
};

struct LoDoc
{
    std::string aKey;
    std::filesystem::path aPath;
    OUString aTitle;
    OUString aTreeTitle;
    std::vector<OUString> aKeywords;
    bool bPublished = true;
    std::map<std::string, OUString> aAnchorLabels;
};

struct LoData
{
    std::filesystem::path aDescriptorPath;
    std::filesystem::path aDescriptorDir;
    std::filesystem::path aSourceRoot;
    std::filesystem::path aHelpRoot;
    std::string aPrimaryModule;
    std::vector<std::string> aModuleOrder;
    std::map<std::string, std::vector<TreeItem>> aModuleTrees;
    std::map<std::string, OUString> aTreeTitles;
    std::vector<std::string> aDocsOrder;
    std::map<std::string, LoDoc> aDocs;
    std::map<std::string, OUString> aTopicIds;
    std::set<std::string> aReferencedAnchors;
    std::map<std::string, std::string> aImageAssets;
    nat::GuideProject* pProject = nullptr;
    std::set<std::string> aPlacedDocs;
    std::map<std::string, OUString> aModuleRootFolders;
    std::map<std::string, OUString> aModuleRootTitles;
    OUString aFirstLeafId;
    bool bWholeProject = false;
    sal_Int32 nNextFolderId = 1;
    std::set<OUString> aUsedIds;
    std::set<std::string> aSelectedKeys;
    std::vector<std::string> aNewDocRefs;
    std::map<std::string, XmlDocPtr> aDomCache;
    std::map<std::string, std::map<std::string, xmlNode*>> aAnchorIndex;
    std::set<std::string> aIndexBuilt;
};

std::filesystem::path FindSourceRoot(const std::filesystem::path& rDescriptorDir)
{
    std::filesystem::path aDir = rDescriptorDir;
    for (int i = 0; i < 8 && !aDir.empty(); ++i)
    {
        for (const std::filesystem::path& aCandidate :
             { aDir / "source", aDir / "helpcontent2" / "source" })
        {
            std::error_code aError;
            if (std::filesystem::is_directory(aCandidate / "text", aError)
                && std::filesystem::is_directory(aCandidate / "auxiliary", aError))
                return aCandidate;
        }
        const std::filesystem::path aParent = aDir.parent_path();
        if (aParent == aDir)
            break;
        aDir = aParent;
    }
    return {};
}

TreeItem ParseTreeTopic(xmlNode* pNode, LoData& rData)
{
    TreeItem aItem;
    aItem.aTitle = NodeContentText(pNode);
    std::string aId = GetAttr(pNode, "id");
    aItem.aTopicKey = NormalizeXhpKey(aId);
    rData.aSelectedKeys.insert(aItem.aTopicKey);
    if (!aItem.aTitle.isEmpty() && !rData.aTreeTitles.count(aItem.aTopicKey))
        rData.aTreeTitles[aItem.aTopicKey] = aItem.aTitle;
    return aItem;
}

TreeItem ParseTreeFolder(xmlNode* pNode, LoData& rData)
{
    TreeItem aItem;
    aItem.bFolder = true;
    aItem.aTitle = CollapseWhitespace(ExpandProduct(FromUtf8(GetAttr(pNode, "title"))));
    if (aItem.aTitle.isEmpty())
        aItem.aTitle = NodeContentText(pNode);
    if (aItem.aTitle.isEmpty())
        aItem.aTitle = FromUtf8(GetAttr(pNode, "id"));
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
    {
        if (pChild->type != XML_ELEMENT_NODE)
            continue;
        const std::string aName = NodeName(pChild);
        if (aName == "topic")
            aItem.aChildren.push_back(ParseTreeTopic(pChild, rData));
        else if (aName == "node" || aName == "help_section")
            aItem.aChildren.push_back(ParseTreeFolder(pChild, rData));
    }
    return aItem;
}

std::vector<TreeItem> ParseTreeFile(const std::filesystem::path& rTreeFile, LoData& rData)
{
    std::vector<TreeItem> aRoots;
    XmlDocPtr pDoc = LoadXml(rTreeFile);
    if (!pDoc)
        return aRoots;
    xmlNode* pRoot = xmlDocGetRootElement(pDoc.get());
    if (!pRoot)
        return aRoots;
    for (xmlNode* pChild = pRoot->children; pChild; pChild = pChild->next)
    {
        if (pChild->type != XML_ELEMENT_NODE)
            continue;
        const std::string aName = NodeName(pChild);
        if (aName == "help_section")
            aRoots.push_back(ParseTreeFolder(pChild, rData));
        else if (aName == "node")
            aRoots.push_back(ParseTreeFolder(pChild, rData));
    }
    return aRoots;
}

void LoadDescriptor(const OUString& rUrl, LoData& rData)
{
    if (!UrlToSystemPath(rUrl, rData.aDescriptorPath))
        ThrowIoError(u"Cannot open the LibreOffice Help documentation tree"_ustr);
    rData.aDescriptorDir = rData.aDescriptorPath.parent_path();
    rData.aSourceRoot = FindSourceRoot(rData.aDescriptorDir);
    if (rData.aSourceRoot.empty())
        ThrowIoError(u"Cannot find the LibreOffice Help source directory"_ustr);
    rData.aHelpRoot = rData.aSourceRoot.parent_path();

    std::vector<TreeItem> aTrees = ParseTreeFile(rData.aDescriptorPath, rData);
    if (aTrees.empty())
        ThrowIoError(u"Not a LibreOffice Help documentation tree"_ustr);
    const std::string aModule = rData.aDescriptorPath.stem().string();
    rData.aPrimaryModule = aModule;
    rData.aModuleOrder.push_back(aModule);
    rData.aModuleTrees[aModule] = std::move(aTrees);

    std::vector<std::string> aKeyOrder;
    for (const std::string& rKey : rData.aSelectedKeys)
        aKeyOrder.push_back(rKey);

    const std::filesystem::path aModuleDir = rData.aSourceRoot / "text" / PathFromUtf8(aModule);
    std::error_code aError;
    if (std::filesystem::is_directory(aModuleDir, aError))
    {
        for (std::filesystem::recursive_directory_iterator it(aModuleDir, aError), end;
             !aError && it != end; it.increment(aError))
        {
            if (!it->is_regular_file(aError) || it->path().extension() != ".xhp")
                continue;
            const std::filesystem::path aRelative
                = std::filesystem::relative(it->path(), rData.aSourceRoot, aError);
            if (aError)
                continue;
            std::string aKey = PathToUtf8(aRelative);
            std::replace(aKey.begin(), aKey.end(), '\\', '/');
            if (rData.aSelectedKeys.insert(aKey).second)
                aKeyOrder.push_back(aKey);
        }
    }

    for (const std::string& rKey : aKeyOrder)
    {
        const std::filesystem::path aFile = rData.aSourceRoot / PathFromUtf8(rKey);
        if (!std::filesystem::is_regular_file(aFile, aError))
            continue;
        LoDoc aDoc;
        aDoc.aKey = rKey;
        aDoc.aPath = aFile;
        auto itTree = rData.aTreeTitles.find(rKey);
        if (itTree != rData.aTreeTitles.end())
            aDoc.aTreeTitle = itTree->second;
        rData.aDocs[rKey] = std::move(aDoc);
        rData.aDocsOrder.push_back(rKey);
    }
}

OUString ShortenLabel(OUString aText, size_t nMax = 140)
{
    if (aText.getLength() > static_cast<sal_Int32>(nMax))
        aText = aText.copy(0, static_cast<sal_Int32>(nMax)) + u"…"_ustr;
    return aText;
}

OUString FindTitle(xmlNode* pNode)
{
    if (!pNode)
        return {};
    if (pNode->type == XML_ELEMENT_NODE && NodeName(pNode) == "meta")
    {
        for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        {
            if (pChild->type != XML_ELEMENT_NODE || NodeName(pChild) != "topic")
                continue;
            if (xmlNode* pTitle = FindChildElement(pChild, "title"))
                return NodeContentText(pTitle);
        }
    }
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
    {
        if (pChild->type == XML_ELEMENT_NODE)
        {
            if (OUString aTitle = FindTitle(pChild); !aTitle.isEmpty())
                return aTitle;
        }
    }
    return {};
}

bool FindTopicStatus(xmlNode* pNode, const std::string& rWantedAttr,
                     std::string& rValue)
{
    if (!pNode)
        return false;
    if (pNode->type == XML_ELEMENT_NODE && NodeName(pNode) == "topic")
    {
        rValue = GetAttr(pNode, rWantedAttr.c_str());
        if (!rValue.empty())
            return true;
    }
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        if (pChild->type == XML_ELEMENT_NODE && FindTopicStatus(pChild, rWantedAttr, rValue))
            return true;
    return false;
}

OUString FirstHeadingText(xmlNode* pNode)
{
    if (!pNode)
        return {};
    if (pNode->type == XML_ELEMENT_NODE)
    {
        const std::string aName = NodeName(pNode);
        const bool bHeading = aName == "h1" || aName == "h2" || aName == "h3" || aName == "h4"
                              || aName == "h5" || aName == "h6";
        const bool bParagraphHeading
            = aName == "paragraph" && GetAttr(pNode, "role") == "heading";
        if (bHeading || bParagraphHeading)
        {
            OUString aText = PlainText(pNode);
            if (!aText.isEmpty())
                return aText;
        }
    }
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
    {
        if (pChild->type == XML_ELEMENT_NODE)
        {
            OUString aText = FirstHeadingText(pChild);
            if (!aText.isEmpty())
                return aText;
        }
    }
    return {};
}

OUString AnchorLabel(xmlNode* pNode)
{
    const std::string aName = NodeName(pNode);
    if (aName == "section")
    {
        OUString aText = FirstHeadingText(pNode);
        if (!aText.isEmpty())
            return ShortenLabel(aText);
        for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        {
            if (pChild->type != XML_ELEMENT_NODE)
                continue;
            const std::string aChild = NodeName(pChild);
            if (aChild == "paragraph" || aChild == "description" || aChild == "note"
                || aChild == "tip" || aChild == "warning" || aChild == "table")
            {
                aText = ShortenLabel(PlainText(pChild));
                if (!aText.isEmpty())
                    return aText;
            }
        }
        return {};
    }
    if (aName == "variable" || aName == "paragraph" || aName == "description"
        || aName == "note" || aName == "tip" || aName == "warning")
        return ShortenLabel(PlainText(pNode));
    return {};
}

std::string ExtractFragment(const std::string& rHref)
{
    const size_t nHash = rHref.find('#');
    if (nHash == std::string::npos || nHash + 1 >= rHref.size())
        return {};
    return TrimAscii(rHref.substr(nHash + 1));
}

void ScanBody(xmlNode* pNode, LoData& rData, LoDoc& rDoc)
{
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
    {
        if (pChild->type != XML_ELEMENT_NODE)
            continue;
        const std::string aName = NodeName(pChild);
        if (aName == "comment")
            continue;
        if (aName == "bookmark")
        {
            for (xmlNode* pGrand = pChild->children; pGrand; pGrand = pGrand->next)
            {
                if (pGrand->type != XML_ELEMENT_NODE || NodeName(pGrand) != "bookmark_value")
                    continue;
                OUString aKeyword = NodeContentText(pGrand);
                if (!aKeyword.isEmpty()
                    && std::find(rDoc.aKeywords.begin(), rDoc.aKeywords.end(), aKeyword)
                           == rDoc.aKeywords.end())
                    rDoc.aKeywords.push_back(aKeyword);
            }
            continue;
        }
        const std::string aId = GetAttr(pChild, "id");
        if (!aId.empty() && !rDoc.aAnchorLabels.count(aId))
        {
            OUString aLabel = AnchorLabel(pChild);
            if (!aLabel.isEmpty())
                rDoc.aAnchorLabels[aId] = aLabel;
        }
        const std::string aHref = GetAttr(pChild, "href");
        if (!aHref.empty()
            && (aHref.find(".xhp") != std::string::npos || aHref.rfind("#", 0) == 0))
        {
            const std::string aFragment = ExtractFragment(aHref);
            if (!aFragment.empty())
                rData.aReferencedAnchors.insert(aFragment);
            if (aHref.find("://") == std::string::npos && aHref.find(".xhp") != std::string::npos)
            {
                const size_t nHash = aHref.find('#');
                const std::string aPathPart
                    = TrimAscii(nHash == std::string::npos ? aHref : aHref.substr(0, nHash));
                if (!aPathPart.empty())
                {
                    const std::string aKey = NormalizeXhpKey(aPathPart);
                    if (aKey.rfind("text/", 0) == 0
                        && aKey.size() >= 4
                        && aKey.substr(aKey.size() - 4) == ".xhp")
                        rData.aNewDocRefs.push_back(aKey);
                }
            }
        }
        ScanBody(pChild, rData, rDoc);
    }
}

void ScanDocs(LoData& rData)
{
    for (size_t iDoc = 0; iDoc < rData.aDocsOrder.size(); ++iDoc)
    {
        const std::string aKey = rData.aDocsOrder[iDoc];
        LoDoc& rDoc = rData.aDocs[aKey];
        XmlDocPtr pDoc = LoadXml(rDoc.aPath);
        if (pDoc)
        {
            xmlNode* pRoot = xmlDocGetRootElement(pDoc.get());
            rDoc.aTitle = FindTitle(pRoot);
            std::string aStatus;
            if (FindTopicStatus(pRoot, "status", aStatus))
                rDoc.bPublished = aStatus != "DRAFT";
            if (xmlNode* pBody = FindDescendantElement(pRoot, "body"))
                ScanBody(pBody, rData, rDoc);
        }
        if (rDoc.aTitle.isEmpty())
            rDoc.aTitle = !rDoc.aTreeTitle.isEmpty()
                              ? rDoc.aTreeTitle
                              : ExpandProduct(FromUtf8(rDoc.aPath.stem().string()));
        if (rDoc.aTitle.isEmpty())
            rDoc.aTitle = u"Untitled"_ustr;

        for (const std::string& rRef : rData.aNewDocRefs)
        {
            if (rRef.empty() || rData.aDocs.count(rRef))
                continue;
            const std::filesystem::path aFile = rData.aSourceRoot / PathFromUtf8(rRef);
            std::error_code aError;
            if (!std::filesystem::is_regular_file(aFile, aError))
                continue;
            LoDoc aDoc;
            aDoc.aKey = rRef;
            aDoc.aPath = aFile;
            auto itTree = rData.aTreeTitles.find(rRef);
            if (itTree != rData.aTreeTitles.end())
                aDoc.aTreeTitle = itTree->second;
            rData.aDocs[rRef] = std::move(aDoc);
            rData.aDocsOrder.push_back(rRef);
        }
        rData.aNewDocRefs.clear();
    }
}

OUString MakeTopicId(LoData& rData, const std::string& rKey)
{
    std::string aSafe;
    bool bLastUnderscore = false;
    for (char c : rKey)
    {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u) || c == '-')
        {
            aSafe += c;
            bLastUnderscore = false;
        }
        else if (c == '_' || !bLastUnderscore)
        {
            aSafe += '_';
            bLastUnderscore = true;
        }
        if (aSafe.size() >= 100)
            break;
    }
    OUString aBase = u"lo_"_ustr + FromUtf8(aSafe);
    OUString aId = aBase;
    sal_Int32 nCounter = 2;
    while (!rData.aUsedIds.insert(aId).second)
        aId = aBase + u"_"_ustr + OUString::number(nCounter++);
    return aId;
}

OUString MakeFolderId(LoData& rData)
{
    for (;;)
    {
        const OUString aId = u"lo_folder_"_ustr + OUString::number(rData.nNextFolderId++);
        if (rData.aUsedIds.insert(aId).second)
            return aId;
    }
}

int ParsePxWidth(const std::string& rWidth)
{
    if (rWidth.empty())
        return 0;
    char* pEnd = nullptr;
    const double fValue = std::strtod(rWidth.c_str(), &pEnd);
    if (pEnd == rWidth.c_str() || !std::isfinite(fValue) || fValue <= 0)
        return 0;
    return static_cast<int>(std::llround(fValue));
}

struct ConvertContext
{
    LoData* pData = nullptr;
    std::string aDocKey;
    std::string aApplication;
    std::set<std::string> aActiveEmbeds;
};

std::string GetOrAddAsset(LoData& rData, const std::string& rSrc,
                          const std::filesystem::path& rDocPath)
{
    if (rSrc.empty() || !rData.pProject)
        return {};
    if (rSrc.find("://") != std::string::npos || rSrc.rfind("data:", 0) == 0)
        return {};
    auto it = rData.aImageAssets.find(rSrc);
    if (it != rData.aImageAssets.end())
        return it->second;
    std::string aRel = TrimAscii(rSrc);
    std::replace(aRel.begin(), aRel.end(), '\\', '/');
    while (!aRel.empty() && aRel.front() == '/')
        aRel.erase(aRel.begin());
    std::vector<std::filesystem::path> aCandidates;
    aCandidates.push_back(rData.aSourceRoot / PathFromUtf8(aRel));
    aCandidates.push_back(rData.aHelpRoot / PathFromUtf8(aRel));
    aCandidates.push_back(rDocPath.parent_path() / PathFromUtf8(aRel));
    std::error_code aError;
    for (const auto& aCandidate : aCandidates)
    {
        std::filesystem::path aNormal = aCandidate.lexically_normal();
        if (!std::filesystem::is_regular_file(aNormal, aError))
            continue;
        std::string aBytes;
        if (!ReadFileBytes(aNormal, aBytes) || aBytes.empty())
            continue;
        const OString aData(aBytes.data(), static_cast<sal_Int32>(aBytes.size()));
        const OUString aAsset = rData.pProject->AddAsset(aData, FromUtf8(rSrc));
        if (!aAsset.isEmpty())
        {
            const std::string aKey = ToUtf8(aAsset);
            rData.aImageAssets[rSrc] = aKey;
            return aKey;
        }
        break;
    }
    rData.aImageAssets[rSrc] = std::string();
    return {};
}

void ResolveHref(const LoData& rData, const std::string& rCurrentKey, const std::string& rHref,
                 std::string& rTargetKey, std::string& rAnchor, OUString& rTarget,
                 bool& rExternal)
{
    rTargetKey.clear();
    rAnchor.clear();
    rExternal = false;
    const std::string aHref = TrimAscii(rHref);
    if (aHref.empty())
    {
        rTarget.clear();
        return;
    }
    if (aHref.find("://") != std::string::npos || aHref.rfind("mailto:", 0) == 0
        || aHref.rfind("ftp:", 0) == 0 || aHref.rfind(".uno:", 0) == 0)
    {
        rExternal = true;
        rTarget = FromUtf8(aHref);
        return;
    }
    rAnchor = ExtractFragment(aHref);
    const size_t nHash = aHref.find('#');
    std::string aPathPart = nHash == std::string::npos ? aHref : aHref.substr(0, nHash);
    aPathPart = TrimAscii(aPathPart);
    if (aPathPart.empty())
    {
        rTarget = rAnchor.empty() ? OUString() : u"#"_ustr + FromUtf8(rAnchor);
        return;
    }
    std::string aKey = NormalizeXhpKey(aPathPart);
    if (aKey.size() < 4 || aKey.substr(aKey.size() - 4) != ".xhp")
    {
        rTarget = FromUtf8(aHref);
        return;
    }
    if (!rData.aDocs.count(aKey))
    {
        rTarget = FromUtf8(aHref);
        return;
    }
    rTargetKey = aKey;
    auto itId = rData.aTopicIds.find(aKey);
    if (itId == rData.aTopicIds.end())
    {
        rTarget = FromUtf8(aHref);
        return;
    }
    rTarget = u"topic:"_ustr + itId->second;
    if (!rAnchor.empty())
        rTarget += u"#"_ustr + FromUtf8(rAnchor);
}

OUString EmbedLabel(const LoData& rData, const std::string& rTargetKey,
                    const std::string& rAnchor, const std::string& rHref)
{
    if (!rTargetKey.empty())
    {
        auto itDoc = rData.aDocs.find(rTargetKey);
        if (itDoc != rData.aDocs.end())
        {
            if (!rAnchor.empty())
            {
                auto itAnchor = itDoc->second.aAnchorLabels.find(rAnchor);
                if (itAnchor != itDoc->second.aAnchorLabels.end() && !itAnchor->second.isEmpty())
                    return itAnchor->second;
            }
            if (!itDoc->second.aTitle.isEmpty())
                return itDoc->second.aTitle;
        }
    }
    if (!rAnchor.empty())
        return FromUtf8(rAnchor);
    return FromUtf8(rHref);
}

xmlDoc* GetCachedDoc(LoData& rData, const std::string& rKey)
{
    auto it = rData.aDomCache.find(rKey);
    if (it != rData.aDomCache.end())
        return it->second.get();
    auto itDoc = rData.aDocs.find(rKey);
    if (itDoc == rData.aDocs.end())
        return nullptr;
    XmlDocPtr pDoc = LoadXml(itDoc->second.aPath);
    if (!pDoc)
        return nullptr;
    xmlDoc* pRaw = pDoc.get();
    rData.aDomCache.emplace(rKey, std::move(pDoc));
    return pRaw;
}

void IndexAnchorNodes(xmlNode* pNode, std::map<std::string, xmlNode*>& rIndex)
{
    if (!pNode)
        return;
    if (pNode->type == XML_ELEMENT_NODE)
    {
        const std::string aName = NodeName(pNode);
        if (aName == "section" || aName == "paragraph" || aName == "variable")
        {
            const std::string aId = GetAttr(pNode, "id");
            if (!aId.empty())
            {
                const std::string aKey = aName + "#" + aId;
                if (!rIndex.count(aKey))
                    rIndex[aKey] = pNode;
            }
        }
    }
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        IndexAnchorNodes(pChild, rIndex);
}

xmlNode* FindAnchoredNode(LoData& rData, const std::string& rKey, const std::string& rAnchor,
                          bool bBlockOrder)
{
    xmlDoc* pDoc = GetCachedDoc(rData, rKey);
    if (!pDoc)
        return nullptr;
    auto& rIndex = rData.aAnchorIndex[rKey];
    if (!rData.aIndexBuilt.count(rKey))
    {
        rData.aIndexBuilt.insert(rKey);
        IndexAnchorNodes(xmlDocGetRootElement(pDoc), rIndex);
    }
    const char* const pBlockOrder[] = { "section", "paragraph", "variable" };
    const char* const pInlineOrder[] = { "variable", "paragraph", "section" };
    const char* const* ppOrder = bBlockOrder ? pBlockOrder : pInlineOrder;
    for (int i = 0; i < 3; ++i)
    {
        const std::string aSearch = std::string(ppOrder[i]) + "#" + rAnchor;
        auto it = rIndex.find(aSearch);
        if (it != rIndex.end())
            return it->second;
    }
    return nullptr;
}

struct InlineEmitter
{
    std::vector<ParsedRun> aRuns;
    bool bLastSpace = true;

    void AppendText(const OUString& rText, const CharState& rState)
    {
        if (rText.isEmpty())
            return;
        OUString aText = ExpandProduct(rText);
        for (sal_Int32 i = 0; i < aText.getLength(); ++i)
        {
            sal_Unicode c = aText[i];
            if (c == u' ' || c == u'\t' || c == u'\n' || c == u'\r')
                c = u' ';
            if (c == u' ')
            {
                if (bLastSpace)
                    continue;
                bLastSpace = true;
            }
            else
                bLastSpace = false;
            if (!aRuns.empty() && aRuns.back().eKind == ParsedRun::Kind::Text
                && aRuns.back().aState == rState)
                aRuns.back().aText += OUString(c);
            else
            {
                ParsedRun aRun;
                aRun.eKind = ParsedRun::Kind::Text;
                aRun.aText = OUString(c);
                aRun.aState = rState;
                aRuns.push_back(std::move(aRun));
            }
        }
    }

    void AppendSpace(const CharState& rState)
    {
        if (!bLastSpace)
            AppendText(u" "_ustr, rState);
    }

    void AddAnchor(const std::string& rId)
    {
        if (rId.empty())
            return;
        ParsedRun aRun;
        aRun.eKind = ParsedRun::Kind::Anchor;
        aRun.aTarget = FromUtf8(rId);
        aRuns.push_back(std::move(aRun));
    }

    void AddLink(const OUString& rLabel, const OUString& rTarget, const CharState& rState)
    {
        if (rTarget.isEmpty())
            return;
        ParsedRun aRun;
        aRun.eKind = ParsedRun::Kind::Link;
        aRun.aCaption = rLabel.isEmpty() ? rTarget : rLabel;
        aRun.aTarget = rTarget;
        aRun.aState = rState;
        aRuns.push_back(std::move(aRun));
        bLastSpace = false;
    }

    void AddImage(const OUString& rAsset, const OUString& rCaption, sal_Int32 nWidthPx)
    {
        if (rAsset.isEmpty())
            return;
        ParsedRun aRun;
        aRun.eKind = ParsedRun::Kind::Image;
        aRun.aTarget = rAsset;
        aRun.aCaption = rCaption;
        aRun.nWidthPx = std::max<sal_Int32>(0, nWidthPx);
        aRuns.push_back(std::move(aRun));
        bLastSpace = false;
    }

    void Finalize()
    {
        for (size_t i = aRuns.size(); i > 0; --i)
        {
            ParsedRun& rRun = aRuns[i - 1];
            if (rRun.eKind != ParsedRun::Kind::Text)
                break;
            while (!rRun.aText.isEmpty() && rRun.aText[rRun.aText.getLength() - 1] == u' ')
                rRun.aText = rRun.aText.copy(0, rRun.aText.getLength() - 1);
            if (!rRun.aText.isEmpty())
                break;
            aRuns.pop_back();
        }
        for (size_t i = aRuns.size(); i > 0; --i)
        {
            const ParsedRun& rRun = aRuns[i - 1];
            if (rRun.eKind == ParsedRun::Kind::Text && rRun.aText.isEmpty())
                aRuns.erase(aRuns.begin() + static_cast<std::ptrdiff_t>(i - 1));
        }
    }
};

void ProcessInlineChildren(xmlNode* pNode, InlineEmitter& rOut, const CharState& rState,
                           ConvertContext& rCtx);

xmlNode* ChooseSwitchChild(xmlNode* pNode, const ConvertContext& rCtx, bool bInline)
{
    auto findName = [&](const char* pName) -> xmlNode*
    {
        for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
            if (pChild->type == XML_ELEMENT_NODE && NodeName(pChild) == pName)
                return pChild;
        return nullptr;
    };
    const std::string aSelect = GetAttr(pNode, "select");
    if (aSelect == "sys")
    {
        if (xmlNode* pDefault = findName(bInline ? "defaultinline" : "default"))
            return pDefault;
        for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
            if (pChild->type == XML_ELEMENT_NODE
                && NodeName(pChild) == (bInline ? "caseinline" : "case"))
                return pChild;
        return nullptr;
    }
    if (aSelect == "appl")
    {
        for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        {
            if (pChild->type != XML_ELEMENT_NODE)
                continue;
            if (NodeName(pChild) == (bInline ? "caseinline" : "case")
                && GetAttr(pChild, "select") == rCtx.aApplication)
                return pChild;
        }
        if (xmlNode* pDefault = findName(bInline ? "defaultinline" : "default"))
            return pDefault;
        for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
            if (pChild->type == XML_ELEMENT_NODE
                && NodeName(pChild) == (bInline ? "caseinline" : "case"))
                return pChild;
        return nullptr;
    }
    if (xmlNode* pDefault = findName(bInline ? "defaultinline" : "default"))
        return pDefault;
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        if (pChild->type == XML_ELEMENT_NODE
            && (NodeName(pChild) == "case" || NodeName(pChild) == "caseinline"
                || NodeName(pChild) == "default" || NodeName(pChild) == "defaultinline"))
            return pChild;
    return nullptr;
}

OUString AltText(xmlNode* pImage)
{
    if (xmlNode* pAlt = FindChildElement(pImage, "alt"))
    {
        OUString aText;
        bool bLastSpace = true;
        AppendPlainText(pAlt, aText, bLastSpace, true);
        return aText.trim();
    }
    std::string aAlt = GetAttr(pImage, "alt");
    return CollapseWhitespace(ExpandProduct(FromUtf8(aAlt)));
}

void HandleImage(xmlNode* pImage, InlineEmitter& rOut, const CharState& rState,
                 ConvertContext& rCtx)
{
    const std::string aSrc = TrimAscii(GetAttr(pImage, "src"));
    const OUString aAlt = AltText(pImage);
    const int nWidth = ParsePxWidth(GetAttr(pImage, "width"));
    if (!aSrc.empty() && rCtx.pData)
    {
        const std::string aAsset = GetOrAddAsset(*rCtx.pData, aSrc,
                                                 rCtx.pData->aDocs[rCtx.aDocKey].aPath);
        if (!aAsset.empty())
        {
            rOut.AddImage(FromUtf8(aAsset), aAlt, nWidth);
            return;
        }
    }
    if (!aAlt.isEmpty())
        rOut.AppendText(aAlt, rState);
}

void ProcessInlineNode(xmlNode* pNode, InlineEmitter& rOut, const CharState& rState,
                       ConvertContext& rCtx)
{
    if (!pNode)
        return;
    if (pNode->type == XML_TEXT_NODE || pNode->type == XML_CDATA_SECTION_NODE)
    {
        const OUString aText
            = FromUtf8(pNode->content ? reinterpret_cast<const char*>(pNode->content) : "");
        rOut.AppendText(aText, rState);
        return;
    }
    if (pNode->type != XML_ELEMENT_NODE)
        return;
    const std::string aName = NodeName(pNode);
    if (aName == "comment" || aName == "bookmark" || aName == "bookmark_value"
        || aName == "meta" || aName == "history" || aName == "alt")
        return;
    if (aName == "br")
    {
        rOut.AppendSpace(rState);
        return;
    }
    if (aName == "emph" || aName == "strong")
    {
        CharState aState = rState;
        aState.bItalic = true;
        if (aName == "strong")
            aState.bBold = true;
        ProcessInlineChildren(pNode, rOut, aState, rCtx);
        return;
    }
    if (aName == "sup" || aName == "sub")
    {
        CharState aState = rState;
        aState.nEscapement = aName == "sup" ? 1 : 2;
        ProcessInlineChildren(pNode, rOut, aState, rCtx);
        return;
    }
    if (aName == "literal" || aName == "input" || aName == "item" || aName == "menuitem"
        || aName == "keycode" || aName == "bascode" || aName == "pycode" || aName == "sqlcode"
        || aName == "widget")
    {
        CharState aState = rState;
        aState.sFontFamily = u"Liberation Mono"_ustr;
        ProcessInlineChildren(pNode, rOut, aState, rCtx);
        return;
    }
    if (aName == "image")
    {
        HandleImage(pNode, rOut, rState, rCtx);
        return;
    }
    if (aName == "link")
    {
        const std::string aHref = GetAttr(pNode, "href");
        OUString aLabel = PlainText(pNode);
        std::string aTargetKey;
        std::string aAnchor;
        OUString aTarget;
        bool bExternal = false;
        ResolveHref(*rCtx.pData, rCtx.aDocKey, aHref, aTargetKey, aAnchor, aTarget, bExternal);
        const bool bSelfPlain = !aTargetKey.empty() && aTargetKey == rCtx.aDocKey
                                && aAnchor.empty();
        if (bSelfPlain || aTarget.isEmpty())
        {
            if (!aLabel.isEmpty())
                rOut.AppendText(aLabel, rState);
            return;
        }
        if (aLabel.isEmpty())
            aLabel = EmbedLabel(*rCtx.pData, aTargetKey, aAnchor, aHref);
        rOut.AddLink(aLabel, aTarget, rState);
        return;
    }
    if (aName == "embed" || aName == "embedvar")
    {
        const std::string aHref = GetAttr(pNode, "href");
        std::string aTargetKey;
        std::string aAnchor;
        OUString aTarget;
        bool bExternal = false;
        ResolveHref(*rCtx.pData, rCtx.aDocKey, aHref, aTargetKey, aAnchor, aTarget, bExternal);
        if (!aTargetKey.empty() && !aAnchor.empty() && rCtx.aActiveEmbeds.size() < 16)
        {
            const std::string aGuard = aTargetKey + "#" + aAnchor;
            if (!rCtx.aActiveEmbeds.count(aGuard))
            {
                if (xmlNode* pTarget = FindAnchoredNode(*rCtx.pData, aTargetKey, aAnchor, false))
                {
                    ConvertContext aTargetCtx = rCtx;
                    aTargetCtx.aDocKey = aTargetKey;
                    aTargetCtx.aActiveEmbeds.insert(aGuard);
                    ProcessInlineNode(pTarget, rOut, rState, aTargetCtx);
                    return;
                }
            }
        }
        if (aTarget.isEmpty())
            return;
        OUString aLabel = EmbedLabel(*rCtx.pData, aTargetKey, aAnchor, aHref);
        rOut.AddLink(aLabel, aTarget, rState);
        return;
    }
    if (aName == "switchinline" || aName == "switch")
    {
        if (xmlNode* pChosen = ChooseSwitchChild(pNode, rCtx, true))
            ProcessInlineNode(pChosen, rOut, rState, rCtx);
        return;
    }
    if (aName == "caseinline" || aName == "defaultinline" || aName == "case"
        || aName == "default")
    {
        ProcessInlineChildren(pNode, rOut, rState, rCtx);
        return;
    }
    const std::string aId = GetAttr(pNode, "id");
    if (!aId.empty() && rCtx.pData->aReferencedAnchors.count(aId))
        rOut.AddAnchor(aId);
    ProcessInlineChildren(pNode, rOut, rState, rCtx);
}

void ProcessInlineChildren(xmlNode* pNode, InlineEmitter& rOut, const CharState& rState,
                           ConvertContext& rCtx)
{
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        ProcessInlineNode(pChild, rOut, rState, rCtx);
}

GuideBlock MakeBlock(ParagraphStyle eStyle, ListKind eList, int nLevel,
                     InlineEmitter& rEmitter, const std::string& rBlockId,
                     const LoData& rData)
{
    rEmitter.Finalize();
    const bool bAnchor = !rBlockId.empty() && rData.aReferencedAnchors.count(rBlockId);
    if (rEmitter.aRuns.empty() && !bAnchor)
        return {};
    nat::content::ParsedPara aPara;
    aPara.eStyle = eStyle;
    aPara.eList = eList;
    aPara.nLevel = static_cast<sal_Int16>(std::clamp(nLevel, 0, 8));
    aPara.aFormat = nat::content::DefaultParagraphFormat(eStyle);
    aPara.aRuns = std::move(rEmitter.aRuns);
    if (bAnchor)
    {
        ParsedRun aAnchorRun;
        aAnchorRun.eKind = ParsedRun::Kind::Anchor;
        aAnchorRun.aTarget = FromUtf8(rBlockId);
        aPara.aRuns.insert(aPara.aRuns.begin(), std::move(aAnchorRun));
    }
    const auto aBlocks = nat::content::ToBlocks({ aPara });
    return aBlocks.empty() ? GuideBlock() : aBlocks.front();
}

bool HasRuns(const GuideBlock& rBlock) { return rBlock.Runs.getLength() > 0; }

void EmitBlock(ConvertContext& rCtx, std::vector<GuideBlock>& rOut, ParagraphStyle eStyle,
               ListKind eList, int nLevel, InlineEmitter& rEmitter, const std::string& rBlockId)
{
    GuideBlock aBlock = MakeBlock(eStyle, eList, nLevel, rEmitter, rBlockId, *rCtx.pData);
    if (HasRuns(aBlock))
        rOut.push_back(std::move(aBlock));
}

void PrependAnchorToBlock(GuideBlock& rBlock, const std::string& rId)
{
    if (rId.empty())
        return;
    GuideRun aAnchor;
    aAnchor.Kind = css::guide::RunKind_ANCHOR;
    aAnchor.Target = FromUtf8(rId);
    css::uno::Sequence<GuideRun> aRuns(rBlock.Runs.getLength() + 1);
    aRuns.getArray()[0] = aAnchor;
    for (sal_Int32 i = 0; i < rBlock.Runs.getLength(); ++i)
        aRuns.getArray()[i + 1] = rBlock.Runs[i];
    rBlock.Runs = aRuns;
}

struct BlockContext
{
    ListKind eList = ListKind::None;
    int nLevel = 0;
    int nEmbedDepth = 0;
    bool bForceQuote = false;
};

void ProcessBlockNode(xmlNode* pNode, const BlockContext& rCtx, ConvertContext& rC,
                      std::vector<GuideBlock>& rOut);

bool IsBlockElementName(const std::string& rName)
{
    return rName == "section" || rName == "paragraph" || rName == "description" || rName == "note"
           || rName == "tip" || rName == "warning" || rName == "h1" || rName == "h2"
           || rName == "h3" || rName == "h4" || rName == "h5" || rName == "h6" || rName == "list"
           || rName == "listitem" || rName == "table" || rName == "embed" || rName == "embedvar"
           || rName == "image" || rName == "switch" || rName == "case" || rName == "default";
}

ParagraphStyle HeadingStyleForLevel(int nLevel, int nEmbedDepth)
{
    const int nEffective = std::clamp(nLevel + (nEmbedDepth > 0 ? 1 : 0), 1, 3);
    if (nEffective <= 1)
        return ParagraphStyle::Heading1;
    if (nEffective == 2)
        return ParagraphStyle::Heading2;
    return ParagraphStyle::Heading3;
}

ParagraphStyle HeadingStyle(const std::string& rTag, int nEmbedDepth)
{
    const int nLevel = rTag == "h1" ? 1 : rTag == "h2" ? 2 : 3;
    return HeadingStyleForLevel(nLevel, nEmbedDepth);
}

void ProcessBlockChildren(xmlNode* pNode, const BlockContext& rCtx, ConvertContext& rC,
                          std::vector<GuideBlock>& rOut)
{
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        ProcessBlockNode(pChild, rCtx, rC, rOut);
}

void ProcessTable(xmlNode* pNode, const BlockContext& rCtx, ConvertContext& rC,
                  std::vector<GuideBlock>& rOut)
{
    std::vector<xmlNode*> aRows;
    std::function<void(xmlNode*)> collectRows = [&](xmlNode* pParent)
    {
        for (xmlNode* pChild = pParent->children; pChild; pChild = pChild->next)
        {
            if (pChild->type != XML_ELEMENT_NODE)
                continue;
            const std::string aName = NodeName(pChild);
            if (aName == "tablerow")
                aRows.push_back(pChild);
            else if (aName == "tablehead" || aName == "tablesection")
                collectRows(pChild);
        }
    };
    collectRows(pNode);
    const std::string aTableId = GetAttr(pNode, "id");
    bool bFirstRow = true;
    for (xmlNode* pRow : aRows)
    {
        InlineEmitter aRowEmitter;
        bool bFirstCell = true;
        for (xmlNode* pCell = pRow->children; pCell; pCell = pCell->next)
        {
            if (pCell->type != XML_ELEMENT_NODE || NodeName(pCell) != "tablecell")
                continue;
            InlineEmitter aCellEmitter;
            ProcessInlineChildren(pCell, aCellEmitter, nat::content::DefaultCharState(OUString(), ParagraphStyle::Normal), rC);
            aCellEmitter.Finalize();
            if (!bFirstCell)
                aRowEmitter.AppendText(u" | "_ustr, CharState());
            for (ParsedRun& rRun : aCellEmitter.aRuns)
            {
                if (rRun.eKind == ParsedRun::Kind::Text)
                    aRowEmitter.AppendText(rRun.aText, rRun.aState);
                else
                    aRowEmitter.aRuns.push_back(std::move(rRun));
            }
            bFirstCell = false;
        }
        EmitBlock(rC, rOut, ParagraphStyle::Normal, rCtx.eList, rCtx.nLevel, aRowEmitter,
                  bFirstRow ? aTableId : std::string());
        bFirstRow = false;
    }
}

void ProcessInlineAsBlock(xmlNode* pNode, const BlockContext& rCtx, ConvertContext& rC,
                          std::vector<GuideBlock>& rOut, ParagraphStyle eStyle,
                          const std::string& rBlockId)
{
    InlineEmitter aEmitter;
    ProcessInlineChildren(pNode, aEmitter,
                          nat::content::DefaultCharState(OUString(), eStyle), rC);
    EmitBlock(rC, rOut, eStyle, rCtx.eList, rCtx.nLevel, aEmitter, rBlockId);
}

void ProcessListItem(xmlNode* pNode, const BlockContext& rCtx, ConvertContext& rC,
                     std::vector<GuideBlock>& rOut)
{
    InlineEmitter aPending;
    auto flushPending = [&]()
    {
        aPending.Finalize();
        if (!aPending.aRuns.empty())
        {
            InlineEmitter aEmitter;
            aEmitter.aRuns = std::move(aPending.aRuns);
            EmitBlock(rC, rOut, ParagraphStyle::Normal, rCtx.eList, rCtx.nLevel, aEmitter,
                      std::string());
            aPending = InlineEmitter();
        }
    };
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
    {
        if (pChild->type == XML_ELEMENT_NODE && IsBlockElementName(NodeName(pChild)))
        {
            const std::string aName = NodeName(pChild);
            if (aName == "paragraph" || aName == "description" || aName == "note"
                || aName == "tip" || aName == "warning" || aName == "list" || aName == "embed"
                || aName == "embedvar" || aName == "table" || aName == "section"
                || aName == "image" || aName == "switch")
            {
                flushPending();
                ProcessBlockNode(pChild, rCtx, rC, rOut);
                continue;
            }
        }
        ProcessInlineNode(pChild, aPending, CharState(), rC);
    }
    flushPending();
}

bool TryExpandBlockEmbed(const std::string& rTargetKey, const std::string& rAnchor,
                         const BlockContext& rCtx, ConvertContext& rC,
                         std::vector<GuideBlock>& rOut)
{
    if (rTargetKey.empty() || rAnchor.empty() || rC.aActiveEmbeds.size() >= 16)
        return false;
    const std::string aGuard = rTargetKey + "#" + rAnchor;
    if (rC.aActiveEmbeds.count(aGuard))
        return false;
    xmlNode* pTarget = FindAnchoredNode(*rC.pData, rTargetKey, rAnchor, true);
    if (!pTarget)
        return false;
    ConvertContext aTargetCtx = rC;
    aTargetCtx.aDocKey = rTargetKey;
    aTargetCtx.aActiveEmbeds.insert(aGuard);
    BlockContext aEmbeddedCtx = rCtx;
    aEmbeddedCtx.nEmbedDepth = rCtx.nEmbedDepth + 1;
    const std::string aName = NodeName(pTarget);
    if (aName == "variable")
    {
        InlineEmitter aEmitter;
        ProcessInlineNode(pTarget, aEmitter,
                          nat::content::DefaultCharState(OUString(), ParagraphStyle::Normal),
                          aTargetCtx);
        EmitBlock(aTargetCtx, rOut, ParagraphStyle::Normal, rCtx.eList, rCtx.nLevel, aEmitter,
                  std::string());
        return true;
    }
    if (aName == "section" || aName == "paragraph" || aName == "description" || aName == "note"
        || aName == "tip" || aName == "warning" || aName == "table" || aName == "list")
    {
        ProcessBlockNode(pTarget, aEmbeddedCtx, aTargetCtx, rOut);
        return true;
    }
    return false;
}

void ProcessBlockNode(xmlNode* pNode, const BlockContext& rCtx, ConvertContext& rC,
                      std::vector<GuideBlock>& rOut)
{
    if (!pNode)
        return;
    if (pNode->type == XML_TEXT_NODE || pNode->type == XML_CDATA_SECTION_NODE)
    {
        const OUString aText
            = FromUtf8(pNode->content ? reinterpret_cast<const char*>(pNode->content) : "");
        if (aText.trim().isEmpty())
            return;
        InlineEmitter aEmitter;
        aEmitter.AppendText(aText, CharState());
        EmitBlock(rC, rOut, ParagraphStyle::Normal, rCtx.eList, rCtx.nLevel, aEmitter,
                  std::string());
        return;
    }
    if (pNode->type != XML_ELEMENT_NODE)
        return;
    const std::string aName = NodeName(pNode);
    if (aName == "comment" || aName == "bookmark" || aName == "bookmark_value"
        || aName == "meta" || aName == "history")
        return;
    const std::string aId = GetAttr(pNode, "id");
    if (aName == "section")
    {
        const size_t nBefore = rOut.size();
        ProcessBlockChildren(pNode, rCtx, rC, rOut);
        if (!aId.empty() && rC.pData->aReferencedAnchors.count(aId))
        {
            if (rOut.size() > nBefore)
                PrependAnchorToBlock(rOut[nBefore], aId);
            else
            {
                InlineEmitter aEmitter;
                aEmitter.AddAnchor(aId);
                EmitBlock(rC, rOut, ParagraphStyle::Normal, rCtx.eList, rCtx.nLevel, aEmitter,
                          std::string());
            }
        }
        return;
    }
    if (aName == "h1" || aName == "h2" || aName == "h3" || aName == "h4" || aName == "h5"
        || aName == "h6")
    {
        const ParagraphStyle eStyle = HeadingStyle(aName, rCtx.nEmbedDepth);
        InlineEmitter aEmitter;
        ProcessInlineChildren(pNode, aEmitter,
                              nat::content::DefaultCharState(OUString(), eStyle), rC);
        EmitBlock(rC, rOut, eStyle, rCtx.eList, rCtx.nLevel, aEmitter, aId);
        return;
    }
    if (aName == "paragraph" || aName == "description" || aName == "note" || aName == "tip"
        || aName == "warning")
    {
        ParagraphStyle eStyle = ParagraphStyle::Normal;
        BlockContext aCtx = rCtx;
        if (aName == "note" || aName == "tip" || aName == "warning")
            eStyle = ParagraphStyle::Quote;
        else
        {
            const std::string aRole = GetAttr(pNode, "role");
            if (aRole == "heading")
            {
                const int nLevel = std::max(1, std::atoi(GetAttr(pNode, "level").c_str()));
                eStyle = HeadingStyleForLevel(nLevel, rCtx.nEmbedDepth);
            }
            else if (aRole == "code")
                eStyle = ParagraphStyle::Code;
            else if (aRole == "listitem" && rCtx.eList == ListKind::None)
            {
                aCtx.eList = ListKind::Bullet;
                aCtx.nLevel = 0;
            }
        }
        InlineEmitter aEmitter;
        ProcessInlineChildren(pNode, aEmitter,
                              nat::content::DefaultCharState(OUString(), eStyle), rC);
        EmitBlock(rC, rOut, eStyle, aCtx.eList, aCtx.nLevel, aEmitter, aId);
        return;
    }
    if (aName == "list")
    {
        const std::string aType = GetAttr(pNode, "type");
        BlockContext aListCtx = rCtx;
        aListCtx.eList = aType == "ordered" ? ListKind::Numbered : ListKind::Bullet;
        if (rCtx.eList != ListKind::None)
            aListCtx.nLevel = rCtx.nLevel + 1;
        else
            aListCtx.nLevel = 0;
        for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        {
            if (pChild->type != XML_ELEMENT_NODE)
                continue;
            const std::string aChild = NodeName(pChild);
            if (aChild == "listitem")
                ProcessListItem(pChild, aListCtx, rC, rOut);
            else if (aChild == "list")
                ProcessBlockNode(pChild, aListCtx, rC, rOut);
        }
        return;
    }
    if (aName == "listitem")
    {
        ProcessListItem(pNode, rCtx, rC, rOut);
        return;
    }
    if (aName == "table")
    {
        ProcessTable(pNode, rCtx, rC, rOut);
        return;
    }
    if (aName == "embed" || aName == "embedvar")
    {
        const std::string aHref = GetAttr(pNode, "href");
        std::string aTargetKey;
        std::string aAnchor;
        OUString aTarget;
        bool bExternal = false;
        ResolveHref(*rC.pData, rC.aDocKey, aHref, aTargetKey, aAnchor, aTarget, bExternal);
        if (!aTargetKey.empty() && TryExpandBlockEmbed(aTargetKey, aAnchor, rCtx, rC, rOut))
            return;
        if (aTarget.isEmpty())
            return;
        InlineEmitter aEmitter;
        aEmitter.AddLink(EmbedLabel(*rC.pData, aTargetKey, aAnchor, aHref), aTarget,
                         nat::content::DefaultCharState(OUString(), ParagraphStyle::Normal));
        EmitBlock(rC, rOut, ParagraphStyle::Normal, rCtx.eList, rCtx.nLevel, aEmitter, aId);
        return;
    }
    if (aName == "image")
    {
        InlineEmitter aEmitter;
        HandleImage(pNode, aEmitter, CharState(), rC);
        EmitBlock(rC, rOut, ParagraphStyle::Normal, rCtx.eList, rCtx.nLevel, aEmitter, aId);
        return;
    }
    if (aName == "switch")
    {
        if (xmlNode* pChosen = ChooseSwitchChild(pNode, rC, false))
            ProcessBlockChildren(pChosen, rCtx, rC, rOut);
        return;
    }
    if (aName == "case" || aName == "default" || aName == "caseinline"
        || aName == "defaultinline")
    {
        ProcessBlockChildren(pNode, rCtx, rC, rOut);
        return;
    }
    bool bHasBlockChild = false;
    for (xmlNode* pChild = pNode->children; pChild; pChild = pChild->next)
        if (pChild->type == XML_ELEMENT_NODE && IsBlockElementName(NodeName(pChild)))
            bHasBlockChild = true;
    if (bHasBlockChild)
        ProcessBlockChildren(pNode, rCtx, rC, rOut);
    else
        ProcessInlineAsBlock(pNode, rCtx, rC, rOut, ParagraphStyle::Normal, aId);
}

std::vector<GuideBlock> ConvertXhpToBlocks(LoData& rData, const LoDoc& rDoc)
{
    std::vector<GuideBlock> aBlocks;
    XmlDocPtr pDoc;
    xmlDoc* pRawDoc = nullptr;
    auto itCache = rData.aDomCache.find(rDoc.aKey);
    if (itCache != rData.aDomCache.end())
        pRawDoc = itCache->second.get();
    else
    {
        pDoc = LoadXml(rDoc.aPath);
        pRawDoc = pDoc.get();
    }
    if (!pRawDoc)
        return aBlocks;
    xmlNode* pRoot = xmlDocGetRootElement(pRawDoc);
    if (!pRoot)
        return aBlocks;
    xmlNode* pBody = FindChildElement(pRoot, "body");
    if (!pBody)
        pBody = FindDescendantElement(pRoot, "body");
    if (!pBody)
        return aBlocks;
    ConvertContext aCtx;
    aCtx.pData = &rData;
    aCtx.aDocKey = rDoc.aKey;
    aCtx.aApplication = ModuleApplication(ModuleFromKey(rDoc.aKey));
    ProcessBlockChildren(pBody, BlockContext(), aCtx, aBlocks);
    return aBlocks;
}

void AddDocTopic(LoData& rData, const std::string& rKey, const OUString& rParent)
{
    auto itDoc = rData.aDocs.find(rKey);
    if (itDoc == rData.aDocs.end())
        return;
    const LoDoc& rDoc = itDoc->second;
    guide::GuideTopic aTopic;
    aTopic.aId = rData.aTopicIds[rKey];
    aTopic.aTitle = rDoc.aTitle;
    aTopic.aParent = rParent;
    const std::vector<GuideBlock> aBlocks = ConvertXhpToBlocks(rData, rDoc);
    aTopic.aContent = BlocksToMarkdown(BlocksToSequence(aBlocks));
    rData.aUsedIds.insert(aTopic.aId);
    for (size_t i = 0; i < rDoc.aKeywords.size(); ++i)
    {
        if (i > 0)
            aTopic.aKeywords += u", "_ustr;
        aTopic.aKeywords += rDoc.aKeywords[i];
    }
    aTopic.eStatus = rDoc.bPublished ? nat::TopicStatus::Done : nat::TopicStatus::Draft;
    aTopic.bExcluded = false;
    auto* pProject = rData.pProject;
    pProject->Topics().push_back(std::move(aTopic));
    rData.aPlacedDocs.insert(rKey);
    const OUString aId = pProject->Topics().back().aId;
    if (rData.aFirstLeafId.isEmpty())
        rData.aFirstLeafId = aId;
}

void ProcessTreeItem(LoData& rData, const TreeItem& rItem, const OUString& rParent,
                     const std::string& rModule)
{
    guide::GuideProject* pProject = rData.pProject;
    if (rItem.bFolder)
    {
        guide::GuideTopic aFolder;
        aFolder.aId = MakeFolderId(rData);
        aFolder.aTitle = rItem.aTitle.isEmpty() ? ModuleDisplayTitle(rModule) : rItem.aTitle;
        aFolder.aParent = rParent;
        aFolder.eStatus = nat::TopicStatus::Done;
        pProject->Topics().push_back(aFolder);
        const OUString aFolderId = pProject->Topics().back().aId;
        if (rParent.isEmpty() && !rData.aModuleRootFolders.count(rModule))
        {
            rData.aModuleRootFolders[rModule] = aFolderId;
            rData.aModuleRootTitles[rModule] = aFolder.aTitle;
        }
        for (const TreeItem& rChild : rItem.aChildren)
            ProcessTreeItem(rData, rChild, aFolderId, rModule);
        return;
    }
    if (rItem.aTopicKey.empty() || rData.aPlacedDocs.count(rItem.aTopicKey))
        return;
    if (!rData.aDocs.count(rItem.aTopicKey))
        return;
    AddDocTopic(rData, rItem.aTopicKey, rParent);
}

void BuildProject(LoData& rData, nat::GuideProject& rProject)
{
    rData.pProject = &rProject;
    for (const std::string& rKey : rData.aDocsOrder)
        rData.aTopicIds[rKey] = MakeTopicId(rData, rKey);
    for (const std::string& rModule : rData.aModuleOrder)
    {
        auto itTree = rData.aModuleTrees.find(rModule);
        if (itTree == rData.aModuleTrees.end())
            continue;
        for (const TreeItem& rRoot : itTree->second)
            ProcessTreeItem(rData, rRoot, OUString(), rModule);
    }
    for (const std::string& rKey : rData.aDocsOrder)
    {
        if (rData.aPlacedDocs.count(rKey))
            continue;
        const std::string aOwner = ModuleFromKey(rKey);
        OUString aParent;
        auto itFolder = rData.aModuleRootFolders.find(aOwner);
        if (itFolder != rData.aModuleRootFolders.end())
            aParent = itFolder->second;
        else
        {
            guide::GuideTopic aFolder;
            aFolder.aId = MakeFolderId(rData);
            aFolder.aTitle = ModuleDisplayTitle(aOwner);
            aFolder.eStatus = nat::TopicStatus::Done;
            rProject.Topics().push_back(aFolder);
            aParent = rProject.Topics().back().aId;
            rData.aModuleRootFolders[aOwner] = aParent;
            rData.aModuleRootTitles[aOwner] = aFolder.aTitle;
        }
        AddDocTopic(rData, rKey, aParent);
    }
}

class LibreOfficeHelpFormat final : public cppu::WeakImplHelper<css::guide::XGuideFormat>
{
public:
    OUString SAL_CALL getId() override { return u"libreoffice-help"_ustr; }
    OUString SAL_CALL getDisplayName() override { return u"LibreOffice Help documentation"_ustr; }
    uno::Sequence<OUString> SAL_CALL getFileExtensions() override
    {
        return { u"tree"_ustr };
    }
    sal_Int32 SAL_CALL getPriority() override { return 10; }

    sal_Bool SAL_CALL canRead(const OUString& rUrl) override
    {
        std::filesystem::path aPath;
        if (!UrlToSystemPath(rUrl, aPath))
            return false;
        const OUString aExt = LowercaseExtension(rUrl);
        std::string aText;
        if (!ReadFileText(aPath, aText))
            return false;
        if (aExt == u"tree")
            return aText.find("<tree_view") != std::string::npos;
        return false;
    }

    sal_Bool SAL_CALL canWrite(const OUString&) override { return false; }

    uno::Reference<css::guide::XGuideProject> SAL_CALL readProject(const OUString& rUrl) override
    {
        try
        {
            LoData aData;
            LoadDescriptor(rUrl, aData);
            ScanDocs(aData);
            nat::GuideProject aProject;
            aProject.Reset();
            aProject.ClearTopics();
            guide::GuideProjectSettings& rSettings = aProject.Settings();
            rSettings.aVersion = u"1.0"_ustr;
            rSettings.aLanguage = u"en-US"_ustr;
            rSettings.aTemplate = u"classic"_ustr;
            rSettings.aCustomCss.clear();
            rSettings.aTitle = u"LibreOffice Help"_ustr;
            if (!aData.aPrimaryModule.empty() && !aData.bWholeProject)
            {
                auto itRoot = aData.aModuleTrees.find(aData.aPrimaryModule);
                OUString aRootTitle;
                if (itRoot != aData.aModuleTrees.end())
                {
                    for (const TreeItem& rRoot : itRoot->second)
                    {
                        if (rRoot.bFolder && !rRoot.aTitle.isEmpty())
                        {
                            aRootTitle = rRoot.aTitle;
                            break;
                        }
                    }
                }
                if (!aRootTitle.isEmpty())
                    rSettings.aTitle
                        = u"LibreOffice Help: "_ustr + aRootTitle;
            }
            BuildProject(aData, aProject);
            if (!aData.aFirstLeafId.isEmpty())
                rSettings.aStartTopic = aData.aFirstLeafId;
            else if (!aProject.Topics().empty())
                rSettings.aStartTopic = aProject.Topics().front().aId;
            return CreateProjectFromNative(std::move(aProject), u"libreoffice-help"_ustr);
        }
        catch (const io::IOException&)
        {
            throw;
        }
        catch (const std::exception& rException)
        {
            ThrowIoError(FromUtf8(rException.what()));
        }
        catch (...)
        {
            ThrowIoError(u"Cannot read the LibreOffice Help project"_ustr);
        }
        return {};
    }

    void SAL_CALL writeProject(const uno::Reference<css::guide::XGuideProject>&,
                               const OUString&) override
    {
        ThrowIoError(u"LibreOffice Help projects are opened read-only; save as a Guide project"_ustr);
    }
};
}
}

extern "C" SAL_DLLPUBLIC_EXPORT css::uno::XInterface*
com_sun_star_comp_guide_LibreOfficeHelpFormat_get_implementation(
    css::uno::XComponentContext*, css::uno::Sequence<css::uno::Any> const&)
{
    return cppu::acquire(new guideservices::LibreOfficeHelpFormat());
}

namespace guideservices
{
uno::Reference<css::guide::XGuideFormat> CreateLibreOfficeHelpFormat()
{
    return uno::Reference<css::guide::XGuideFormat>(new LibreOfficeHelpFormat());
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
