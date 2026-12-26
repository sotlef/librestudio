/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guideexport.hxx"

#include "guidezip.hxx"
#include "guidetemplate.hxx"

#include <com/sun/star/beans/PropertyState.hpp>
#include <com/sun/star/beans/PropertyValue.hpp>
#include <com/sun/star/document/XDocumentProperties.hpp>
#include <com/sun/star/document/XDocumentPropertiesSupplier.hpp>
#include <com/sun/star/frame/Desktop.hpp>
#include <com/sun/star/frame/DispatchHelper.hpp>
#include <com/sun/star/frame/XController.hpp>
#include <com/sun/star/frame/XDesktop2.hpp>
#include <com/sun/star/frame/XFrame.hpp>
#include <com/sun/star/frame/XModel.hpp>
#include <com/sun/star/frame/XStorable.hpp>
#include <com/sun/star/lang/XComponent.hpp>
#include <com/sun/star/uno/Any.hxx>
#include <com/sun/star/uno/Sequence.hxx>
#include <comphelper/processfactory.hxx>
#include <osl/detail/file.h>
#include <osl/file.hxx>
#include <osl/process.h>
#include <rtl/strbuf.hxx>
#include <rtl/ustrbuf.hxx>
#include <sal/log.hxx>
#include <unotools/tempfile.hxx>

#include <algorithm>
#include <ctime>
#include <functional>
#include <map>
#include <set>
#include <vector>

namespace uno = com::sun::star::uno;
namespace beans = com::sun::star::beans;
namespace lang = com::sun::star::lang;
namespace frame = com::sun::star::frame;
namespace document = com::sun::star::document;
namespace css = com::sun::star;

namespace guide
{
namespace
{
bool WriteBytesFile(const OUString& rUrl, const OString& rBytes)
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

bool WriteUtf8File(const OUString& rUrl, const OUString& rText)
{
    return WriteBytesFile(rUrl, OUStringToOString(rText, RTL_TEXTENCODING_UTF8));
}

OUString EscapeHtmlText(const OUString& rText)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
        {
            case u'&': aOut.append("&amp;"); break;
            case u'<': aOut.append("&lt;"); break;
            case u'>': aOut.append("&gt;"); break;
            case u'"': aOut.append("&quot;"); break;
            default: aOut.append(c); break;
        }
    }
    return aOut.makeStringAndClear();
}

OUString SafeFileName(const OUString& rId)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rId.getLength(); ++i)
    {
        const sal_Unicode c = rId[i];
        if ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')
            || c == u'-' || c == u'_')
            aOut.append(c);
        else
            aOut.append(u'_');
    }
    if (aOut.isEmpty())
        return u"topic"_ustr;
    return aOut.makeStringAndClear();
}

OUString HtmlToPlainText(const OUString& rHtml)
{
    OUStringBuffer aOut;
    bool bInTag = false;
    bool bTagNameEnded = false;
    bool bSpace = true;
    OUString aTagName;
    auto appendChar = [&](sal_Unicode c)
    {
        if (c == u' ' || c == u'\t' || c == u'\n' || c == u'\r')
        {
            if (!bSpace)
            {
                aOut.append(u' ');
                bSpace = true;
            }
        }
        else
        {
            aOut.append(c);
            bSpace = false;
        }
    };
    for (sal_Int32 i = 0; i < rHtml.getLength(); ++i)
    {
        const sal_Unicode c = rHtml[i];
        if (bInTag)
        {
            if (c == u'>')
            {
                bInTag = false;
                OUString aName = aTagName;
                while (aName.startsWith(u"/"_ustr))
                    aName = aName.copy(1);
                if (aName == u"p" || aName == u"div" || aName == u"br" || aName == u"li"
                    || aName == u"h1" || aName == u"h2" || aName == u"h3" || aName == u"h4"
                    || aName == u"h5" || aName == u"h6" || aName == u"tr" || aName == u"pre"
                    || aName == u"blockquote" || aName == u"figure" || aName == u"figcaption"
                    || aName == u"section" || aName == u"hr" || aName == u"ul" || aName == u"ol")
                    appendChar(u' ');
            }
            else if (!bTagNameEnded
                     && ((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z')
                         || (c >= u'0' && c <= u'9') || (c == u'/' && aTagName.isEmpty())))
                aTagName += OUStringChar(c);
            else
                bTagNameEnded = true;
            continue;
        }
        if (c == u'<')
        {
            bInTag = true;
            bTagNameEnded = false;
            aTagName.clear();
            continue;
        }
        if (c == u'&')
        {
            const sal_Int32 nSemi = rHtml.indexOf(u';', i + 1);
            if (nSemi > i && nSemi - i <= 10)
            {
                const OUString aEntity = rHtml.copy(i + 1, nSemi - i - 1);
                sal_Unicode cDecoded = 0;
                if (aEntity == u"amp")
                    cDecoded = u'&';
                else if (aEntity == u"lt")
                    cDecoded = u'<';
                else if (aEntity == u"gt")
                    cDecoded = u'>';
                else if (aEntity == u"quot")
                    cDecoded = u'"';
                else if (aEntity == u"apos" || aEntity == u"#39")
                    cDecoded = u'\'';
                else if (aEntity == u"nbsp")
                    cDecoded = u' ';
                if (cDecoded)
                {
                    appendChar(cDecoded);
                    i = nSemi;
                    continue;
                }
            }
        }
        appendChar(c);
    }
    OUString aResult = aOut.makeStringAndClear();
    while (aResult.endsWith(u" "_ustr))
        aResult = aResult.copy(0, aResult.getLength() - 1);
    return aResult;
}

std::vector<OUString> SplitKeywords(const OUString& rKeywords)
{
    std::vector<OUString> aResult;
    sal_Int32 nStart = 0;
    for (sal_Int32 i = 0; i <= rKeywords.getLength(); ++i)
    {
        const bool bEnd = i == rKeywords.getLength();
        const sal_Unicode c = bEnd ? 0 : rKeywords[i];
        if (bEnd || c == u',' || c == u';')
        {
            OUString aPart = rKeywords.copy(nStart, i - nStart).trim();
            if (!aPart.isEmpty())
                aResult.push_back(aPart);
            nStart = i + 1;
        }
    }
    return aResult;
}

OUString EscapeJsString(const OUString& rText)
{
    OUStringBuffer aOut(u"\"");
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        switch (c)
        {
            case u'\\': aOut.append(u"\\\\"); break;
            case u'"': aOut.append(u"\\\""); break;
            case u'\n': aOut.append(u"\\n"); break;
            case u'\r': aOut.append(u"\\r"); break;
            case u'\t': aOut.append(u"\\t"); break;
            case u'<': aOut.append(u"\\u003c"); break;
            case u'>': aOut.append(u"\\u003e"); break;
            default: aOut.append(c); break;
        }
    }
    aOut.append(u'"');
    return aOut.makeStringAndClear();
}

const char* const pSearchScript = R"JS((function() {
    var input = document.getElementById('guide-search');
    var list = document.getElementById('guide-search-results');
    if (!input || !list)
        return;
    var index = window.GUIDE_SEARCH_INDEX || [];
    function clearList() {
        while (list.firstChild)
            list.removeChild(list.firstChild);
    }
    function run() {
        var query = input.value.replace(/^\s+|\s+$/g, '').toLowerCase();
        clearList();
        if (!query)
            return;
        var terms = query.split(/\s+/);
        var count = 0;
        for (var i = 0; i < index.length && count < 50; ++i) {
            var entry = index[i];
            var haystack = (entry.t + ' ' + entry.k + ' ' + entry.x).toLowerCase();
            var matches = true;
            for (var j = 0; j < terms.length; ++j) {
                if (haystack.indexOf(terms[j]) < 0) {
                    matches = false;
                    break;
                }
            }
            if (!matches)
                continue;
            var item = document.createElement('li');
            var link = document.createElement('a');
            link.href = entry.u;
            link.textContent = entry.t;
            item.appendChild(link);
            var pos = entry.x.toLowerCase().indexOf(terms[0]);
            if (pos >= 0) {
                var start = pos > 40 ? pos - 40 : 0;
                var end = start + 120;
                var text = entry.x.substring(start, end);
                if (start > 0)
                    text = '\u2026' + text;
                if (end < entry.x.length)
                    text += '\u2026';
                var summary = document.createElement('span');
                summary.className = 'summary';
                summary.textContent = text;
                item.appendChild(summary);
            }
            list.appendChild(item);
            ++count;
        }
        if (!count) {
            var empty = document.createElement('li');
            empty.className = 'none';
            empty.textContent = 'No results';
            list.appendChild(empty);
        }
    }
    input.addEventListener('input', run);
    if (input.form)
        input.form.addEventListener('submit', function(event) {
            event.preventDefault();
            run();
        });
})();
)JS";

OUString CommonStyle()
{
    return u"nav.toc h2 a{color:inherit;text-decoration:none;}"
           ".nav-links{margin:12px 0 0;}"
           "li > ul:empty{display:none;}"
           ".search{margin:8px 0;}"
           ".search input{width:100%;box-sizing:border-box;padding:4px 6px;border:1px solid #bbb;"
           "border-radius:3px;background:#fff;color:#222;font:inherit;}"
           ".search ul{list-style:none;padding:0;margin:4px 0 0;}"
           ".search li{margin:4px 0;}"
           ".search a{text-decoration:none;}"
           ".search .summary{display:block;font-size:9pt;color:#777;}"
           ".search .none{font-size:9pt;color:#888;}"
           ".breadcrumbs{font-size:9pt;margin-bottom:12px;color:#777;}"
           ".breadcrumbs a{color:inherit;}"
           ".pager{display:flex;justify-content:space-between;gap:12px;margin-top:24px;"
           "padding-top:12px;border-top:1px solid #bbb;}"
           ".pager a{text-decoration:none;color:inherit;font-weight:bold;}"
           ".subject-index{list-style:none;padding-left:0;}"
           ".subject-index li{margin:4px 0;}"
           ".subject-index .term{font-weight:bold;}"
           "section.page{margin-bottom:32px;padding-bottom:16px;border-bottom:1px solid #ddd;}"
           "section.page:last-child{border-bottom:none;}"_ustr;
}

OUString PageFor(const OUString& rTitle, const OUString& rProjectTitle, const OUString& rToc,
                 const OUString& rBody, const GuideProjectSettings& rSettings,
                 const OUString& rHomeHref, const OUString& rTermsHref)
{
    const OUString aLang = rSettings.aLanguage.isEmpty() ? u"en"_ustr : rSettings.aLanguage;
    OUString aMeta;
    if (!rSettings.aAuthor.isEmpty())
        aMeta += u"<meta name=\"author\" content=\""_ustr + EscapeHtmlText(rSettings.aAuthor)
                 + u"\">"_ustr;
    if (!rSettings.aVersion.isEmpty())
        aMeta += u"<meta name=\"version\" content=\""_ustr + EscapeHtmlText(rSettings.aVersion)
                 + u"\">"_ustr;
    OUString aMetaText;
    if (!rSettings.aAuthor.isEmpty())
        aMetaText += rSettings.aAuthor;
    if (!rSettings.aVersion.isEmpty())
    {
        if (!aMetaText.isEmpty())
            aMetaText += u" · "_ustr;
        aMetaText += u"v"_ustr + rSettings.aVersion;
    }
    OUString aFooter;
    if (!aMetaText.isEmpty())
        aFooter = u"<p class=\"meta\">"_ustr + EscapeHtmlText(aMetaText) + u"</p>"_ustr;
    return u"<!DOCTYPE html>\n<html lang=\""_ustr + EscapeHtmlText(aLang)
           + u"\"><head><meta charset=\"utf-8\">"_ustr
           + u"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"_ustr
           + aMeta + u"<title>"_ustr + EscapeHtmlText(rTitle)
           + u"</title><link rel=\"stylesheet\" href=\"style.css\"></head><body>"_ustr
           + u"<nav class=\"toc\"><h2><a href=\""_ustr + EscapeHtmlText(rHomeHref) + u"\">"_ustr
           + EscapeHtmlText(rProjectTitle)
           + u"</a></h2><div class=\"search\"><input type=\"search\" id=\"guide-search\" "
             "placeholder=\"Search\" aria-label=\"Search\" autocomplete=\"off\">"
             "<ul id=\"guide-search-results\"></ul></div>"_ustr
           + rToc + u"<p class=\"nav-links\"><a href=\""_ustr + EscapeHtmlText(rTermsHref)
           + u"\">Subject Index</a></p>"_ustr + aFooter + u"</nav><main class=\"content\">"_ustr
           + rBody
           + u"</main><script src=\"search-index.js\"></script><script src=\"search.js\">"
             "</script></body></html>\n"_ustr;
}

OUString StyleForTemplate(const OUString& rTemplate)
{
    if (rTemplate == u"minimal"_ustr)
        return u"body{margin:0 auto;max-width:860px;padding:24px 32px;font-family:sans-serif;"
               "color:#111;line-height:1.55;}"
               "nav.toc{margin-bottom:24px;padding-bottom:12px;border-bottom:1px solid #ddd;}"
               "nav.toc h2{font-size:16pt;margin:0 0 8px;}"
               "nav.toc ul{list-style:none;padding-left:16px;margin:0;}"
               "nav.toc a{text-decoration:none;color:#0366d6;}"
               "nav.toc a:hover{text-decoration:underline;}"
               "main.content{padding:0;}"
               "h1,h2,h3{color:#111;line-height:1.25;margin:0.6em 0 0.3em;}"
               "h1{font-size:24pt;}"
               "h2{font-size:18pt;}"
               "h3{font-size:14pt;}"
               "p{margin:0.4em 0;}"
               "blockquote{margin:0.6em 0;padding-left:8pt;border-left:3px solid #ddd;color:#555;}"
               "pre{margin:0.6em 0;font-family:'Liberation Mono','DejaVu Sans Mono',monospace;"
               "font-size:11pt;background:#f6f8fa;padding:8pt 12pt;white-space:pre-wrap;}"
               "hr{border:none;border-top:1px solid #bbb;margin:12pt 0;}"
               "figure{margin:8pt 0;}"
               "figcaption{font-size:9pt;color:#555;margin-top:2pt;}"
               "ul,ol{margin-top:0;margin-bottom:0;padding-left:24pt;}"
               "li{margin:0;}"_ustr + CommonStyle();
    if (rTemplate == u"dark"_ustr)
        return u"body{margin:0;font-family:sans-serif;display:flex;min-height:100vh;color:#ddd;"
               "background:#121212;}"
               "nav.toc{width:240px;padding:16px;background:#1b1b1b;border-right:1px solid #333;}"
               "nav.toc h2{color:#fff;}"
               "nav.toc ul{list-style:none;padding-left:16px;}"
               "nav.toc a{text-decoration:none;color:#7cb7ff;}"
               "main.content{padding:24px 32px;max-width:860px;line-height:1.5;}"
               "h1,h2,h3{color:#fff;line-height:1.25;margin:0;font-family:sans-serif;}"
               "h1{font-size:24pt;}"
               "h2{font-size:18pt;}"
               "h3{font-size:14pt;}"
               "p{margin:0;}"
               "blockquote{margin-left:0;margin-right:0;padding-left:8pt;border-left:3px solid #444;"
               "color:#aaa;}"
               "pre{margin:0;font-family:'Liberation Mono','DejaVu Sans Mono',monospace;"
               "font-size:11pt;background:#1f1f1f;color:#ddd;padding:8pt 12pt;white-space:pre-wrap;}"
               "hr{border:none;border-top:1px solid #555;margin:12pt 0;}"
               "figure{margin:8pt 0;}"
               "figcaption{font-size:9pt;color:#aaa;margin-top:2pt;}"
               "ul,ol{margin-top:0;margin-bottom:0;padding-left:24pt;}"
               "li{margin:0;}"_ustr + CommonStyle();
    return u"body{margin:0;font-family:sans-serif;display:flex;min-height:100vh;color:#222;}"
           "nav.toc{width:240px;padding:16px;background:#f4f4f4;border-right:1px solid #ddd;}"
           "nav.toc ul{list-style:none;padding-left:16px;}"
           "nav.toc a{text-decoration:none;color:#1a4f8b;}"
           "main.content{padding:24px 32px;max-width:860px;line-height:1.5;}"
           "h1,h2,h3{color:#1a4f8b;line-height:1.25;margin:0;font-family:sans-serif;}"
           "h1{font-size:24pt;}"
           "h2{font-size:18pt;}"
           "h3{font-size:14pt;}"
           "p{margin:0;}"
           "blockquote{margin-left:0;margin-right:0;padding-left:8pt;border-left:3px solid #ddd;color:#555;}"
           "pre{margin:0;font-family:'Liberation Mono','DejaVu Sans Mono',monospace;"
           "font-size:11pt;background:#f6f8fa;padding:8pt 12pt;white-space:pre-wrap;}"
           "hr{border:none;border-top:1px solid #bbb;margin:12pt 0;}"
           "figure{margin:8pt 0;}"
           "figcaption{font-size:9pt;color:#555;margin-top:2pt;}"
           "ul,ol{margin-top:0;margin-bottom:0;padding-left:24pt;}"
           "li{margin:0;}"_ustr + CommonStyle();
}
OUString ResolveTopicHref(const OUString& rUrl, ExportFormat eFormat)
{
    if (!rUrl.startsWith(u"topic:"))
        return rUrl;
    const OUString aRest = rUrl.copy(6);
    const sal_Int32 nHash = aRest.indexOf(u'#');
    const OUString aId = nHash >= 0 ? aRest.copy(0, nHash) : aRest;
    const OUString aAnchor = nHash >= 0 ? aRest.copy(nHash + 1) : OUString();
    switch (eFormat)
    {
        case ExportFormat::HtmlSingle:
        case ExportFormat::Pdf:
        case ExportFormat::Odt:
        case ExportFormat::Docx:
            if (!aAnchor.isEmpty())
                return u"#"_ustr + aAnchor;
            return u"#topic-"_ustr + SafeFileName(aId);
        case ExportFormat::Epub:
        {
            OUString aResult = SafeFileName(aId) + u".xhtml"_ustr;
            if (!aAnchor.isEmpty())
                aResult += u"#"_ustr + aAnchor;
            return aResult;
        }
        default:
        {
            OUString aResult = SafeFileName(aId) + u".html"_ustr;
            if (!aAnchor.isEmpty())
                aResult += u"#"_ustr + aAnchor;
            return aResult;
        }
    }
}

using TopicChildren = std::map<OUString, std::vector<const GuideTopic*>>;

TopicChildren BuildTopicChildren(const ExportContext& rContext)
{
    TopicChildren aChildren;
    std::map<OUString, const GuideTopic*> aById;
    for (const GuideTopic* pTopic : rContext.rOrder)
        aById[pTopic->aId] = pTopic;
    for (const GuideTopic* pTopic : rContext.rOrder)
    {
        OUString aParent = pTopic->aParent;
        OUString aEffective;
        std::set<OUString> aSeen;
        while (!aParent.isEmpty() && aSeen.insert(aParent).second)
        {
            if (rContext.rIncluded.count(aParent))
            {
                aEffective = aParent;
                break;
            }
            auto it = aById.find(aParent);
            if (it == aById.end())
                break;
            aParent = it->second->aParent;
        }
        aChildren[aEffective].push_back(pTopic);
    }
    return aChildren;
}

using KeywordIndex
    = std::map<OUString, std::pair<OUString, std::vector<const GuideTopic*>>>;

KeywordIndex BuildKeywordIndex(const ExportContext& rContext)
{
    KeywordIndex aIndex;
    for (const GuideTopic* pTopic : rContext.rOrder)
    {
        for (const OUString& rKeyword : SplitKeywords(pTopic->aKeywords))
        {
            auto& rEntry = aIndex[rKeyword.toAsciiLowerCase()];
            if (rEntry.first.isEmpty())
                rEntry.first = rKeyword;
            if (rEntry.second.empty() || rEntry.second.back() != pTopic)
                rEntry.second.push_back(pTopic);
        }
    }
    return aIndex;
}

bool BodyStartsWithH1(const OUString& rBody)
{
    return rBody.trim().startsWithIgnoreAsciiCase(u"<h1"_ustr);
}

OUString MakePropertyValueName(const char* pName)
{
    return OUString::createFromAscii(pName);
}

uno::Sequence<beans::PropertyValue>
    MakeArgs(std::initializer_list<std::pair<const char*, uno::Any>> rArgs)
{
    uno::Sequence<beans::PropertyValue> aSeq(static_cast<sal_Int32>(rArgs.size()));
    auto* pArray = aSeq.getArray();
    sal_Int32 nIndex = 0;
    for (const auto& [pName, rValue] : rArgs)
    {
        pArray[nIndex].Name = MakePropertyValueName(pName);
        pArray[nIndex].Handle = 0;
        pArray[nIndex].Value = rValue;
        pArray[nIndex].State = beans::PropertyState_DIRECT_VALUE;
        ++nIndex;
    }
    return aSeq;
}

OUString CurrentUtcTimestamp()
{
    const std::time_t nNow = std::time(nullptr);
    std::tm aTm{};
#ifdef _WIN32
    gmtime_s(&aTm, &nNow);
#else
    gmtime_r(&nNow, &aTm);
#endif
    char aBuf[32];
    std::strftime(aBuf, sizeof(aBuf), "%Y-%m-%dT%H:%M:%SZ", &aTm);
    return OUString::createFromAscii(aBuf);
}

OUString UniqueBookId(const GuideProject& rProject)
{
    const OUString aSourceText = rProject.ProjectTitle() + rProject.Url();
    const OString aSource = OUStringToOString(aSourceText, RTL_TEXTENCODING_UTF8);
    sal_uInt64 nHash = 1469598103934665603ULL;
    for (sal_Int32 i = 0; i < aSource.getLength(); ++i)
    {
        nHash ^= static_cast<unsigned char>(aSource[i]);
        nHash *= 1099511628211ULL;
    }
    OUStringBuffer aOut(u"urn:librestudio:guide:");
    for (int nShift = 60; nShift >= 0; nShift -= 4)
    {
        const sal_Int32 nDigit = static_cast<sal_Int32>((nHash >> nShift) & 0xf);
        aOut.append(nDigit < 10 ? sal_Unicode(u'0' + nDigit) : sal_Unicode(u'a' + nDigit - 10));
    }
    return aOut.makeStringAndClear();
}

OUString MediaTypeForPath(const OUString& rPath)
{
    const sal_Int32 nDot = rPath.lastIndexOf(u'.');
    const OUString aExt = nDot >= 0 ? rPath.copy(nDot + 1).toAsciiLowerCase() : OUString();
    if (aExt == u"png")
        return u"image/png"_ustr;
    if (aExt == u"jpg" || aExt == u"jpeg")
        return u"image/jpeg"_ustr;
    if (aExt == u"gif")
        return u"image/gif"_ustr;
    if (aExt == u"svg")
        return u"image/svg+xml"_ustr;
    if (aExt == u"webp")
        return u"image/webp"_ustr;
    if (aExt == u"bmp")
        return u"image/bmp"_ustr;
    if (aExt == u"css")
        return u"text/css"_ustr;
    return u"application/octet-stream"_ustr;
}

OUString XhtmlFragment(const OUString& rHtml)
{
    OUStringBuffer aOut;
    const sal_Int32 nLen = rHtml.getLength();
    for (sal_Int32 i = 0; i < nLen; ++i)
    {
        const sal_Unicode c = rHtml[i];
        if (c != u'<')
        {
            aOut.append(c);
            continue;
        }
        const sal_Int32 nTagStart = i;
        sal_Int32 j = i + 1;
        bool bClosing = false;
        if (j < nLen && rHtml[j] == u'/')
        {
            bClosing = true;
            ++j;
        }
        const sal_Int32 nNameStart = j;
        while (j < nLen
               && ((rHtml[j] >= u'a' && rHtml[j] <= u'z')
                   || (rHtml[j] >= u'A' && rHtml[j] <= u'Z')
                   || (rHtml[j] >= u'0' && rHtml[j] <= u'9')))
            ++j;
        const OUString aName = rHtml.copy(nNameStart, j - nNameStart).toAsciiLowerCase();
        bool bInQuote = false;
        sal_Unicode cQuote = 0;
        while (j < nLen)
        {
            const sal_Unicode tc = rHtml[j];
            if (bInQuote)
            {
                if (tc == cQuote)
                    bInQuote = false;
            }
            else if (tc == u'"' || tc == u'\'')
            {
                bInQuote = true;
                cQuote = tc;
            }
            else if (tc == u'>')
                break;
            ++j;
        }
        if (j >= nLen)
        {
            aOut.append(rHtml.subView(nTagStart));
            break;
        }
        const OUString aTag = rHtml.copy(nTagStart, j - nTagStart + 1);
        const bool bVoid = !bClosing
                           && (aName == u"br" || aName == u"hr" || aName == u"img"
                               || aName == u"meta" || aName == u"link" || aName == u"input");
        if (bVoid && !aTag.endsWith(u"/>"))
        {
            aOut.append(aTag.copy(0, aTag.getLength() - 1));
            aOut.append(u" />");
        }
        else
            aOut.append(aTag);
        i = j;
    }
    return aOut.makeStringAndClear();
}

OUString XhtmlPage(const OUString& rTitle, const OUString& rBody, const OUString& rLang)
{
    return u"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n"
           "<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\""_ustr
           + EscapeHtmlText(rLang) + u"\" lang=\""_ustr + EscapeHtmlText(rLang)
           + u"\"><head><meta charset=\"utf-8\"/><title>"_ustr + EscapeHtmlText(rTitle)
           + u"</title><link rel=\"stylesheet\" type=\"text/css\" href=\"style.css\"/></head>"
             "<body>"_ustr
           + rBody + u"</body></html>\n"_ustr;
}

OUString EpubStyle()
{
    return u"body{margin:5%;font-family:serif;line-height:1.45;}"
           "h1,h2,h3{line-height:1.25;margin:0.7em 0 0.3em;}"
           "h1{font-size:1.8em;}h2{font-size:1.4em;}h3{font-size:1.2em;}"
           "blockquote{margin:0.6em 0;padding-left:0.8em;border-left:0.2em solid #ccc;"
           "color:#555;}"
           "pre{white-space:pre-wrap;font-family:monospace;background:#f5f5f5;padding:0.5em;}"
           "figure{margin:0.8em 0;}figcaption{font-size:0.85em;color:#555;}"
           "ul,ol{padding-left:1.5em;}"
           "ul.subject-index{list-style:none;padding-left:0;}"_ustr;
}

OUString RewriteMarkdownTopicLinks(const OUString& rMarkdown)
{
    OUStringBuffer aOut;
    sal_Int32 i = 0;
    const sal_Int32 nLen = rMarkdown.getLength();
    while (i < nLen)
    {
        const sal_Int32 nClose = rMarkdown.indexOf(u"]("_ustr, i);
        if (nClose < 0)
        {
            aOut.append(rMarkdown.subView(i));
            break;
        }
        aOut.append(rMarkdown.subView(i, nClose + 2 - i));
        sal_Int32 nPos = nClose + 2;
        const bool bAngle = nPos < nLen && rMarkdown[nPos] == u'<';
        const sal_Int32 nTargetStart = bAngle ? nPos + 1 : nPos;
        sal_Int32 nTargetEnd = nTargetStart;
        while (nTargetEnd < nLen && rMarkdown[nTargetEnd] != u')'
               && !(bAngle && rMarkdown[nTargetEnd] == u'>'))
            ++nTargetEnd;
        const OUString aTarget = rMarkdown.copy(nTargetStart, nTargetEnd - nTargetStart);
        if (aTarget.startsWith(u"topic:"))
        {
            const OUString aRest = aTarget.copy(6);
            const sal_Int32 nHash = aRest.indexOf(u'#');
            const OUString aId = nHash >= 0 ? aRest.copy(0, nHash) : aRest;
            const OUString aAnchor = nHash >= 0 ? aRest.copy(nHash + 1) : OUString();
            const OUString aNewTarget
                = aAnchor.isEmpty() ? u"#topic-"_ustr + SafeFileName(aId) : u"#"_ustr + aAnchor;
            aOut.append(aNewTarget);
            i = nTargetEnd;
        }
        else
        {
            aOut.append(rMarkdown.subView(nPos, nTargetEnd - nPos));
            i = nTargetEnd;
        }
    }
    return aOut.makeStringAndClear();
}

OUString ShiftMarkdownHeadings(const OUString& rText, int nDelta)
{
    OUStringBuffer aOut;
    bool bInFence = false;
    sal_Int32 nPos = 0;
    const sal_Int32 nLen = rText.getLength();
    while (nPos <= nLen)
    {
        sal_Int32 nEnd = rText.indexOf(u'\n', nPos);
        if (nEnd < 0)
            nEnd = nLen;
        const OUString aLine = rText.copy(nPos, nEnd - nPos);
        const OUString aTrim = aLine.trim();
        const bool bFenceLine = aTrim.startsWith(u"```") || aTrim.startsWith(u"~~~");
        if (bFenceLine)
            bInFence = !bInFence;
        if (!bInFence && !bFenceLine)
        {
            sal_Int32 nHashes = 0;
            while (nHashes < aLine.getLength() && aLine[nHashes] == u'#')
                ++nHashes;
            if (nHashes >= 1 && nHashes <= 6 && nHashes < aLine.getLength()
                && aLine[nHashes] == u' ')
            {
                const int nLevel = std::clamp<int>(static_cast<int>(nHashes) + nDelta, 1, 6);
                for (int k = 0; k < nLevel; ++k)
                    aOut.append(u'#');
                aOut.append(aLine.subView(nHashes));
            }
            else
                aOut.append(aLine);
        }
        else
            aOut.append(aLine);
        if (nEnd < nLen)
        {
            aOut.append(u'\n');
            nPos = nEnd + 1;
        }
        else
            break;
    }
    return aOut.makeStringAndClear();
}

OUString StripMatchingTitle(const OUString& rMarkdown, const OUString& rTitle)
{
    sal_Int32 nPos = 0;
    while (nPos < rMarkdown.getLength() && (rMarkdown[nPos] == u'\n' || rMarkdown[nPos] == u'\r'))
        ++nPos;
    if (nPos >= rMarkdown.getLength() || rMarkdown[nPos] != u'#')
        return rMarkdown;
    sal_Int32 nEnd = rMarkdown.indexOf(u'\n', nPos);
    if (nEnd < 0)
        nEnd = rMarkdown.getLength();
    const OUString aLine = rMarkdown.copy(nPos, nEnd - nPos).trim();
    if (!aLine.startsWith(u"# "))
        return rMarkdown;
    OUString aHeading = aLine.copy(2).trim();
    while (aHeading.endsWith(u"#"_ustr) && aHeading.getLength() > 1)
        aHeading = aHeading.copy(0, aHeading.getLength() - 1).trim();
    if (aHeading.toAsciiLowerCase() != rTitle.trim().toAsciiLowerCase())
        return rMarkdown;
    sal_Int32 nRest = nEnd < rMarkdown.getLength() ? nEnd + 1 : nEnd;
    while (nRest < rMarkdown.getLength()
           && (rMarkdown[nRest] == u'\n' || rMarkdown[nRest] == u'\r'))
        ++nRest;
    return rMarkdown.copy(nRest);
}

void WriteProjectAssets(const ExportContext& rContext, const OUString& rDir, bool& rOk)
{
    rOk = true;
    for (const auto& [rName, rData] : rContext.rProject.Assets())
    {
        if (!WriteBytesFile(rDir + u"/"_ustr + rName, rData))
        {
            rOk = false;
            return;
        }
    }
}

OUString BuildHtmlToc(const ExportContext& rContext,
                      const std::function<OUString(const OUString&)>& rHref)
{
    const TopicChildren aChildren = BuildTopicChildren(rContext);
    std::function<void(const OUString&, OUString&)> tocLevel
        = [&](const OUString& rParent, OUString& rOut)
    {
        auto it = aChildren.find(rParent);
        if (it == aChildren.end())
            return;
        OUString aItems;
        for (const GuideTopic* pTopic : it->second)
        {
            aItems += u"<li><a href=\""_ustr + rHref(pTopic->aId) + u"\">"_ustr
                      + EscapeHtmlText(pTopic->aTitle) + u"</a>"_ustr;
            tocLevel(pTopic->aId, aItems);
            aItems += u"</li>"_ustr;
        }
        if (!aItems.isEmpty())
            rOut += u"<ul>"_ustr + aItems + u"</ul>"_ustr;
    };
    OUString aToc;
    tocLevel(OUString(), aToc);
    return aToc;
}

OUString BuildSubjectIndexHtml(const ExportContext& rContext,
                               const std::function<OUString(const OUString&)>& rHref)
{
    const KeywordIndex aIndex = BuildKeywordIndex(rContext);
    if (aIndex.empty())
        return u"<p>No keywords defined.</p>"_ustr;
    OUString aBody = u"<ul class=\"subject-index\">"_ustr;
    for (const auto& rItem : aIndex)
    {
        const auto& rEntry = rItem.second;
        aBody += u"<li><span class=\"term\">"_ustr + EscapeHtmlText(rEntry.first)
                 + u"</span> \u2014 "_ustr;
        bool bFirst = true;
        for (const GuideTopic* pTopic : rEntry.second)
        {
            if (!bFirst)
                aBody += u", "_ustr;
            bFirst = false;
            aBody += u"<a href=\""_ustr + rHref(pTopic->aId) + u"\">"_ustr
                     + EscapeHtmlText(pTopic->aTitle) + u"</a>"_ustr;
        }
        aBody += u"</li>"_ustr;
    }
    aBody += u"</ul>"_ustr;
    return aBody;
}

bool FileExists(const OUString& rPath)
{
    OUString aUrl = rPath;
    if (!aUrl.startsWith(u"file:"))
    {
        OUString aConverted;
        if (osl::FileBase::getFileURLFromSystemPath(aUrl, aConverted) == osl::FileBase::E_None)
            aUrl = aConverted;
    }
    osl::File aFile(aUrl);
    const bool bOk = aFile.open(osl_File_OpenFlag_Read) == osl::FileBase::E_None;
    if (bOk)
        aFile.close();
    return bOk;
}

OUString FindProgramInPath(const OUString& rName)
{
    rtl_uString* pValue = nullptr;
    if (osl_getEnvironment(OUString(u"PATH"_ustr).pData, &pValue) == osl_Process_E_None && pValue)
    {
        const OUString aPath(pValue);
        rtl_uString_release(pValue);
        sal_Int32 nStart = 0;
        while (nStart <= aPath.getLength())
        {
            sal_Int32 nEnd = aPath.indexOf(u':', nStart);
            if (nEnd < 0)
                nEnd = aPath.getLength();
            const OUString aDir = aPath.copy(nStart, nEnd - nStart);
            if (!aDir.isEmpty())
            {
                const OUString aCandidate = aDir + u"/"_ustr + rName;
                if (FileExists(aCandidate))
                    return aCandidate;
            }
            nStart = nEnd + 1;
        }
    }
    static const char* const aKnown[] = {
        "/usr/lib64/qt6/libexec/qhelpgenerator",
        "/usr/lib/qt6/libexec/qhelpgenerator",
        "/usr/lib/x86_64-linux-gnu/qt6/libexec/qhelpgenerator",
        "/usr/libexec/qt6/qhelpgenerator",
        "/usr/lib/qt5/libexec/qhelpgenerator",
        "/usr/lib/x86_64-linux-gnu/qt5/libexec/qhelpgenerator",
    };
    for (const char* pPath : aKnown)
    {
        const OUString aCandidate = OUString::createFromAscii(pPath);
        if (FileExists(aCandidate))
            return aCandidate;
    }
    return OUString();
}

bool RunProgram(const OUString& rProgramPath, const std::vector<OUString>& rArgs,
                OUString& rError)
{
    OUString aExeUrl;
    if (osl::FileBase::getFileURLFromSystemPath(rProgramPath, aExeUrl)
        != osl::FileBase::E_None)
        aExeUrl = rProgramPath;
    std::vector<rtl_uString*> aArgs;
    aArgs.reserve(rArgs.size());
    for (const OUString& rArg : rArgs)
        aArgs.push_back(rArg.pData);
    oslProcess hProcess = nullptr;
    const oslProcessError eRC = osl_executeProcess(
        aExeUrl.pData, aArgs.empty() ? nullptr : aArgs.data(),
        static_cast<sal_uInt32>(aArgs.size()), osl_Process_WAIT | osl_Process_HIDDEN, nullptr,
        nullptr, nullptr, 0, &hProcess);
    if (eRC != osl_Process_E_None)
    {
        rError = u"Cannot run the help compiler"_ustr;
        return false;
    }
    oslProcessInfo aInfo{};
    aInfo.Size = sizeof(aInfo);
    bool bOk = false;
    if (osl_getProcessInfo(hProcess, osl_Process_EXITCODE, &aInfo) == osl_Process_E_None)
        bOk = aInfo.Code == 0;
    osl_freeProcessHandle(hProcess);
    if (!bOk)
    {
        rError = u"The help compiler failed"_ustr;
        return false;
    }
    return true;
}

OString Base64Encode(const OString& rData)
{
    static const char aTable[]
        = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    OStringBuffer aOut;
    const sal_Int32 nLen = rData.getLength();
    for (sal_Int32 i = 0; i < nLen; i += 3)
    {
        const unsigned char b0 = static_cast<unsigned char>(rData[i]);
        const unsigned char b1
            = i + 1 < nLen ? static_cast<unsigned char>(rData[i + 1]) : 0;
        const unsigned char b2
            = i + 2 < nLen ? static_cast<unsigned char>(rData[i + 2]) : 0;
        aOut.append(aTable[b0 >> 2]);
        aOut.append(aTable[((b0 & 3) << 4) | (b1 >> 4)]);
        aOut.append(i + 1 < nLen ? aTable[((b1 & 15) << 2) | (b2 >> 6)] : '=');
        aOut.append(i + 2 < nLen ? aTable[b2 & 63] : '=');
    }
    return aOut.makeStringAndClear();
}

OUString EmbedDocumentImages(const OUString& rHtml, const GuideProject& rProject)
{
    OUStringBuffer aOut;
    sal_Int32 i = 0;
    const sal_Int32 nLen = rHtml.getLength();
    while (i < nLen)
    {
        const sal_Int32 nSrc = rHtml.indexOf(u"src=\""_ustr, i);
        if (nSrc < 0)
        {
            aOut.append(rHtml.subView(i));
            break;
        }
        aOut.append(rHtml.subView(i, nSrc + 5 - i));
        const sal_Int32 nValueStart = nSrc + 5;
        const sal_Int32 nValueEnd = rHtml.indexOf(u'"', nValueStart);
        if (nValueEnd < 0)
        {
            aOut.append(rHtml.subView(nValueStart));
            break;
        }
        const OUString aPath = rHtml.copy(nValueStart, nValueEnd - nValueStart);
        const OString* pData = rProject.FindAsset(aPath);
        if (pData)
        {
            aOut.append(u"data:"_ustr + MediaTypeForPath(aPath) + u";base64,"_ustr
                        + OStringToOUString(Base64Encode(*pData), RTL_TEXTENCODING_ASCII_US));
        }
        else
            aOut.append(aPath);
        i = nValueEnd;
    }
    return aOut.makeStringAndClear();
}

OUString BuildDocumentHtml(const ExportContext& rContext, bool bToc)
{
    const GuideProject& rProject = rContext.rProject;
    const GuideProjectSettings& rSettings = rProject.Settings();
    const OUString aProjectTitle = rProject.ProjectTitle();
    const OUString aLang = rSettings.aLanguage.isEmpty() ? u"en"_ustr : rSettings.aLanguage;
    OUString aHtml = u"<!DOCTYPE html>\n<html lang=\""_ustr + EscapeHtmlText(aLang)
                     + u"\"><head><meta charset=\"utf-8\"><title>"_ustr
                     + EscapeHtmlText(aProjectTitle) + u"</title></head><body><h1>"_ustr
                     + EscapeHtmlText(aProjectTitle) + u"</h1>"_ustr;
    OUString aMeta;
    if (!rSettings.aAuthor.isEmpty())
        aMeta += rSettings.aAuthor;
    if (!rSettings.aVersion.isEmpty())
    {
        if (!aMeta.isEmpty())
            aMeta += u" · "_ustr;
        aMeta += u"v"_ustr + rSettings.aVersion;
    }
    if (!aMeta.isEmpty())
        aHtml += u"<p>"_ustr + EscapeHtmlText(aMeta) + u"</p>"_ustr;
    auto href = [](const OUString& rId) -> OUString
    { return u"#topic-"_ustr + SafeFileName(rId); };
    if (bToc)
    {
        aHtml += u"<h2>Contents</h2>"_ustr;
        aHtml += BuildHtmlToc(rContext, href);
    }
    for (const GuideTopic* pTopic : rContext.rOrder)
    {
        const OUString aAnchor = u"topic-"_ustr + SafeFileName(pTopic->aId);
        OUString aBody = rContext.rBodies.at(pTopic->aId);
        aBody = aBody.replaceAll(u"<a id=\""_ustr, u"<a name=\""_ustr);
        aBody = EmbedDocumentImages(aBody, rProject);
        if (BodyStartsWithH1(aBody))
        {
            const sal_Int32 nGt = aBody.indexOf(u'>');
            if (nGt >= 0)
                aHtml += aBody.copy(0, nGt + 1) + u"<a name=\""_ustr + aAnchor + u"\"></a>"_ustr
                         + aBody.subView(nGt + 1);
            else
                aHtml += aBody;
        }
        else
            aHtml += u"<h1><a name=\""_ustr + aAnchor + u"\"></a>"_ustr
                     + EscapeHtmlText(pTopic->aTitle) + u"</h1>"_ustr + aBody;
    }
    aHtml += u"</body></html>\n"_ustr;
    return aHtml;
}

bool LoadDocumentWithWriter(const OUString& rUrl, const OUString& rLoadFilter,
                            const OUString& rTitle, const OUString& rAuthor,
                            uno::Reference<lang::XComponent>& rDoc, OUString& rError)
{
    try
    {
        const uno::Reference<uno::XComponentContext> xContext
            = comphelper::getProcessComponentContext();
        const uno::Reference<frame::XDesktop2> xDesktop(frame::Desktop::create(xContext));
        if (!xDesktop.is())
        {
            rError = u"Cannot start the document converter"_ustr;
            return false;
        }
        std::vector<beans::PropertyValue> aArgs;
        {
            beans::PropertyValue aProp;
            aProp.Name = "Hidden";
            aProp.Handle = 0;
            aProp.Value <<= true;
            aProp.State = beans::PropertyState_DIRECT_VALUE;
            aArgs.push_back(aProp);
            aProp.Name = "MacroExecutionMode";
            aProp.Value <<= sal_Int32(0);
            aArgs.push_back(aProp);
            if (!rLoadFilter.isEmpty())
            {
                aProp.Name = "FilterName";
                aProp.Value <<= rLoadFilter;
                aArgs.push_back(aProp);
            }
        }
        const uno::Sequence<beans::PropertyValue> aLoadArgs(aArgs.data(),
                                                            static_cast<sal_Int32>(aArgs.size()));
        rDoc = uno::Reference<lang::XComponent>(
            xDesktop->loadComponentFromURL(rUrl, u"_blank"_ustr, 0, aLoadArgs),
            uno::UNO_QUERY);
        if (!rDoc.is())
        {
            rError = u"Cannot load the Writer document"_ustr;
            return false;
        }
        if (!rTitle.isEmpty() || !rAuthor.isEmpty())
        {
            uno::Reference<document::XDocumentPropertiesSupplier> xPropsSupplier(rDoc,
                                                                                  uno::UNO_QUERY);
            if (xPropsSupplier.is())
            {
                uno::Reference<document::XDocumentProperties> xProps
                    = xPropsSupplier->getDocumentProperties();
                if (xProps.is())
                {
                    if (!rTitle.isEmpty())
                        xProps->setTitle(rTitle);
                    if (!rAuthor.isEmpty())
                        xProps->setAuthor(rAuthor);
                }
            }
        }
        return true;
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("guide", "Writer document import failed: " << rException.Message);
        rError = u"Cannot load the Writer document"_ustr;
        return false;
    }
}

bool LoadHtmlWithWriter(const OUString& rHtmlUrl, const OUString& rTitle, const OUString& rAuthor,
                        uno::Reference<lang::XComponent>& rDoc, OUString& rError)
{
    return LoadDocumentWithWriter(rHtmlUrl, u"HTML (StarWriter)"_ustr, rTitle, rAuthor, rDoc,
                                  rError);
}

bool StoreWithWriter(const ExportContext& rContext, const OUString& rHtmlUrl,
                     const OUString& rOutUrl, const OUString& rFilterName, OUString& rError)
{
    uno::Reference<lang::XComponent> xDoc;
    if (!LoadHtmlWithWriter(rHtmlUrl, rContext.rProject.ProjectTitle(),
                            rContext.rProject.Settings().aAuthor, xDoc, rError))
        return false;
    try
    {
        const sal_Int32 nSlash = rOutUrl.lastIndexOf('/');
        if (nSlash > 0)
            osl::Directory::createPath(rOutUrl.copy(0, nSlash));
        uno::Reference<frame::XStorable> xStorable(xDoc, uno::UNO_QUERY);
        if (!xStorable.is())
        {
            xDoc->dispose();
            rError = u"Cannot store the document"_ustr;
            return false;
        }
        const auto aStoreArgs = MakeArgs({ { "FilterName", uno::Any(rFilterName) },
                                           { "Overwrite", uno::Any(true) } });
        xStorable->storeToURL(rOutUrl, aStoreArgs);
        xDoc->dispose();
        return true;
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("guide", "Writer document export failed: " << rException.Message);
        try
        {
            xDoc->dispose();
        }
        catch (const uno::Exception&)
        {
        }
        rError = u"Cannot store the document"_ustr;
        return false;
    }
}


}

std::vector<OUString> DefaultExportSelection(const GuideProject& rProject)
{
    std::vector<OUString> aResult;
    for (const GuideTopic& rTopic : rProject.Topics())
    {
        bool bInclude = true;
        const GuideTopic* pCurrent = &rTopic;
        std::set<OUString> aSeen;
        while (pCurrent && aSeen.insert(pCurrent->aId).second)
        {
            if (pCurrent->bExcluded)
            {
                bInclude = false;
                break;
            }
            if (pCurrent->aParent.isEmpty())
                break;
            pCurrent = rProject.Find(pCurrent->aParent);
        }
        if (bInclude)
            aResult.push_back(rTopic.aId);
    }
    return aResult;
}

bool CollectExportTopics(const GuideProject& rProject, const std::vector<OUString>& rSelected,
                         std::vector<const GuideTopic*>& rOrder, std::set<OUString>& rIncluded,
                         OUString& rError)
{
    rOrder.clear();
    rIncluded.clear();
    if (rProject.Topics().empty())
    {
        rError = u"The project has no topics"_ustr;
        return false;
    }
    const std::set<OUString> aSelected(rSelected.begin(), rSelected.end());
    if (aSelected.empty())
    {
        rError = u"No topics are selected for export"_ustr;
        return false;
    }
    std::set<OUString> aKnown;
    for (const GuideTopic& rTopic : rProject.Topics())
        aKnown.insert(rTopic.aId);
    std::set<OUString> aVisited;
    std::function<void(const OUString&)> collect = [&](const OUString& rParent)
    {
        for (const GuideTopic& rTopic : rProject.Topics())
        {
            const OUString aParent = aKnown.count(rTopic.aParent) ? rTopic.aParent : OUString();
            if (aParent != rParent || !aVisited.insert(rTopic.aId).second)
                continue;
            if (aSelected.count(rTopic.aId))
                rOrder.push_back(&rTopic);
            collect(rTopic.aId);
        }
    };
    collect(OUString());
    if (rOrder.empty())
    {
        rError = u"No topics are selected for export"_ustr;
        return false;
    }
    for (const GuideTopic* pTopic : rOrder)
        rIncluded.insert(pTopic->aId);
    return true;
}

std::function<OUString(const OUString&)> TopicLinkResolver(ExportFormat eFormat)
{
    return [eFormat](const OUString& rUrl) { return ResolveTopicHref(rUrl, eFormat); };
}

bool ExportHtmlFiles(const ExportContext& rContext, const OUString& rIndexUrl, bool bSingle,
                     OUString& rError)
{
    const GuideProject& rProject = rContext.rProject;
    const GuideProjectSettings& rSettings = rProject.Settings();
    const OUString aProjectTitle = rProject.ProjectTitle();
    const sal_Int32 nSlash = rIndexUrl.lastIndexOf('/');
    const OUString aDir = nSlash > 0 ? rIndexUrl.copy(0, nSlash) : OUString();
    if (!aDir.isEmpty())
        osl::Directory::createPath(aDir);

    OString aStyle
        = OUStringToOString(StyleForTemplate(rSettings.aTemplate), RTL_TEXTENCODING_UTF8);
    if (!rSettings.aCustomCss.isEmpty() && !rProject.ReadCustomCss(aStyle))
    {
        rError = u"Cannot read the custom CSS file"_ustr;
        return false;
    }

    auto topicHref = [&](const OUString& rId) -> OUString
    {
        if (bSingle)
            return u"#topic-"_ustr + SafeFileName(rId);
        return SafeFileName(rId) + u".html"_ustr;
    };
    const OUString aToc = BuildHtmlToc(rContext, topicHref);

    auto breadcrumbFor = [&](const GuideTopic& rTopic) -> OUString
    {
        OUString aHtml = u"<nav class=\"breadcrumbs\"><a href=\""_ustr
                         + (bSingle ? u"#top"_ustr : u"index.html"_ustr) + u"\">"_ustr
                         + EscapeHtmlText(aProjectTitle) + u"</a>"_ustr;
        std::vector<const GuideTopic*> aTrail;
        OUString aParentId = rTopic.aParent;
        std::set<OUString> aSeen;
        while (!aParentId.isEmpty() && aSeen.insert(aParentId).second)
        {
            const GuideTopic* pParent = rProject.Find(aParentId);
            if (!pParent)
                break;
            if (rContext.rIncluded.count(pParent->aId))
                aTrail.push_back(pParent);
            aParentId = pParent->aParent;
        }
        for (auto it = aTrail.rbegin(); it != aTrail.rend(); ++it)
            aHtml += u" / <a href=\""_ustr + topicHref((*it)->aId) + u"\">"_ustr
                     + EscapeHtmlText((*it)->aTitle) + u"</a>"_ustr;
        aHtml += u" / <span>"_ustr + EscapeHtmlText(rTopic.aTitle) + u"</span></nav>"_ustr;
        return aHtml;
    };

    auto pagerFor = [&](size_t nIndex) -> OUString
    {
        OUString aHtml = u"<nav class=\"pager\">"_ustr;
        if (nIndex > 0)
        {
            const GuideTopic* pPrev = rContext.rOrder[nIndex - 1];
            aHtml += u"<a class=\"prev\" href=\""_ustr + topicHref(pPrev->aId) + u"\">&larr; "_ustr
                     + EscapeHtmlText(pPrev->aTitle) + u"</a>"_ustr;
        }
        else
            aHtml += u"<span></span>"_ustr;
        if (nIndex + 1 < rContext.rOrder.size())
        {
            const GuideTopic* pNext = rContext.rOrder[nIndex + 1];
            aHtml += u"<a class=\"next\" href=\""_ustr + topicHref(pNext->aId) + u"\">"_ustr
                     + EscapeHtmlText(pNext->aTitle) + u" &rarr;</a>"_ustr;
        }
        aHtml += u"</nav>"_ustr;
        return aHtml;
    };

    const OUString aSubjectBody
        = u"<h1>Subject Index</h1>"_ustr + BuildSubjectIndexHtml(rContext, topicHref);

    OUString aSearchIndex = u"window.GUIDE_SEARCH_INDEX = [\n"_ustr;
    for (size_t i = 0; i < rContext.rOrder.size(); ++i)
    {
        const GuideTopic* pTopic = rContext.rOrder[i];
        if (i > 0)
            aSearchIndex += u",\n"_ustr;
        aSearchIndex += u"{\"u\":"_ustr + EscapeJsString(topicHref(pTopic->aId))
                        + u",\"t\":"_ustr + EscapeJsString(pTopic->aTitle)
                        + u",\"k\":"_ustr + EscapeJsString(pTopic->aKeywords)
                        + u",\"x\":"_ustr
                        + EscapeJsString(HtmlToPlainText(rContext.rBodies.at(pTopic->aId)))
                        + u"}"_ustr;
    }
    aSearchIndex += u"\n];\n"_ustr;

    if (!WriteBytesFile(aDir + u"/style.css"_ustr, aStyle)
        || !WriteUtf8File(aDir + u"/search-index.js"_ustr, aSearchIndex)
        || !WriteUtf8File(aDir + u"/search.js"_ustr, OUString::createFromAscii(pSearchScript)))
    {
        rError = u"Cannot write the HTML output"_ustr;
        return false;
    }
    bool bAssetsOk = false;
    WriteProjectAssets(rContext, aDir, bAssetsOk);
    if (!bAssetsOk)
    {
        rError = u"Cannot write the HTML output"_ustr;
        return false;
    }

    OUString aStartId = rSettings.aStartTopic;
    if (aStartId.isEmpty() || !rContext.rIncluded.count(aStartId))
        aStartId = rContext.rOrder.front()->aId;

    if (bSingle)
    {
        OUString aBody = u"<h1 id=\"top\">"_ustr + EscapeHtmlText(aProjectTitle) + u"</h1>"_ustr;
        for (const GuideTopic* pTopic : rContext.rOrder)
        {
            aBody += u"<section class=\"page\" id=\"topic-"_ustr + SafeFileName(pTopic->aId)
                     + u"\">"_ustr + breadcrumbFor(*pTopic) + rContext.rBodies.at(pTopic->aId)
                     + u"</section>"_ustr;
        }
        aBody += u"<section class=\"page\" id=\"subject-index\">"_ustr + aSubjectBody
                 + u"</section>"_ustr;
        if (!WriteUtf8File(rIndexUrl,
                           PageFor(aProjectTitle, aProjectTitle, aToc, aBody, rSettings,
                                   u"#top"_ustr, u"#subject-index"_ustr)))
        {
            rError = u"Cannot write the HTML index"_ustr;
            return false;
        }
        return true;
    }

    for (size_t i = 0; i < rContext.rOrder.size(); ++i)
    {
        const GuideTopic* pTopic = rContext.rOrder[i];
        const OUString aBody
            = breadcrumbFor(*pTopic) + rContext.rBodies.at(pTopic->aId) + pagerFor(i);
        const OUString aUrl = aDir + u"/"_ustr + SafeFileName(pTopic->aId) + u".html"_ustr;
        if (!WriteUtf8File(aUrl, PageFor(pTopic->aTitle, aProjectTitle, aToc, aBody, rSettings,
                                         u"index.html"_ustr, u"terms.html"_ustr)))
        {
            rError = u"Cannot write the HTML output"_ustr;
            return false;
        }
    }
    const OUString aTermsBody
        = u"<nav class=\"breadcrumbs\"><a href=\"index.html\">"_ustr
          + EscapeHtmlText(aProjectTitle) + u"</a> / <span>Subject Index</span></nav>"_ustr
          + aSubjectBody;
    if (!WriteUtf8File(aDir + u"/terms.html"_ustr,
                       PageFor(u"Subject Index"_ustr, aProjectTitle, aToc, aTermsBody, rSettings,
                               u"index.html"_ustr, u"terms.html"_ustr)))
    {
        rError = u"Cannot write the HTML output"_ustr;
        return false;
    }
    OUString aIndexBody = u"<h1>"_ustr + EscapeHtmlText(aProjectTitle) + u"</h1>"_ustr;
    if (const GuideTopic* pStart = rProject.Find(aStartId))
        aIndexBody += u"<p><a href=\""_ustr + topicHref(pStart->aId) + u"\">"_ustr
                      + u"Start reading: "_ustr + EscapeHtmlText(pStart->aTitle) + u"</a></p>"_ustr;
    aIndexBody += u"<p>Published by LibreStudio Guide.</p>"_ustr;
    if (!WriteUtf8File(rIndexUrl, PageFor(aProjectTitle, aProjectTitle, aToc, aIndexBody, rSettings,
                                          u"index.html"_ustr, u"terms.html"_ustr)))
    {
        rError = u"Cannot write the HTML index"_ustr;
        return false;
    }
    return true;
}

bool ExportMarkdownFile(const ExportContext& rContext, const OUString& rFileUrl, OUString& rError)
{
    const GuideProject& rProject = rContext.rProject;
    const GuideProjectSettings& rSettings = rProject.Settings();
    const sal_Int32 nSlash = rFileUrl.lastIndexOf('/');
    const OUString aDir = nSlash > 0 ? rFileUrl.copy(0, nSlash) : OUString();
    if (!aDir.isEmpty())
        osl::Directory::createPath(aDir);

    auto topicAnchor = [](const OUString& rId) -> OUString
    { return u"topic-"_ustr + SafeFileName(rId); };
    auto topicHref = [&](const OUString& rId) -> OUString { return u"#"_ustr + topicAnchor(rId); };

    OUStringBuffer aMd;
    aMd.append(u"# "_ustr + rProject.ProjectTitle() + u"\n\n"_ustr);
    OUString aMeta;
    if (!rSettings.aAuthor.isEmpty())
        aMeta += rSettings.aAuthor;
    if (!rSettings.aVersion.isEmpty())
    {
        if (!aMeta.isEmpty())
            aMeta += u" · "_ustr;
        aMeta += u"v"_ustr + rSettings.aVersion;
    }
    if (!aMeta.isEmpty())
        aMd.append(u"_"_ustr + aMeta + u"_\n\n"_ustr);

    const TopicChildren aChildren = BuildTopicChildren(rContext);
    std::function<void(const OUString&, int, OUString&)> tocItems
        = [&](const OUString& rParent, int nDepth, OUString& rOut)
    {
        auto itChildren = aChildren.find(rParent);
        if (itChildren == aChildren.end())
            return;
        for (const GuideTopic* pTopic : itChildren->second)
        {
            for (int i = 0; i < nDepth; ++i)
                rOut += u"  "_ustr;
            rOut += u"- ["_ustr + pTopic->aTitle + u"]("_ustr + topicHref(pTopic->aId) + u")\n"_ustr;
            tocItems(pTopic->aId, nDepth + 1, rOut);
        }
    };
    if (rContext.rOrder.size() > 1)
    {
        aMd.append(u"## Contents\n\n"_ustr);
        OUString aToc;
        tocItems(OUString(), 0, aToc);
        aMd.append(aToc + u"\n"_ustr);
    }

    for (const GuideTopic* pTopic : rContext.rOrder)
    {
        OUString aBody = RewriteMarkdownTopicLinks(
            ExpandTemplateText(pTopic->aContent, rProject, *pTopic));
        aBody = StripMatchingTitle(aBody, pTopic->aTitle);
        aBody = ShiftMarkdownHeadings(aBody, 2).trim();
        aMd.append(u"\n<a id=\""_ustr + topicAnchor(pTopic->aId) + u"\"></a>\n\n"_ustr);
        aMd.append(u"## "_ustr + pTopic->aTitle + u"\n\n"_ustr);
        if (!aBody.isEmpty())
            aMd.append(aBody + u"\n"_ustr);
    }

    const KeywordIndex aIndex = BuildKeywordIndex(rContext);
    if (!aIndex.empty())
    {
        aMd.append(u"\n## Subject Index\n\n"_ustr);
        for (const auto& rItem : aIndex)
        {
            const auto& rEntry = rItem.second;
            aMd.append(u"- **"_ustr + rEntry.first + u"**: "_ustr);
            bool bFirst = true;
            for (const GuideTopic* pTopic : rEntry.second)
            {
                if (!bFirst)
                    aMd.append(u", "_ustr);
                bFirst = false;
                aMd.append(u"["_ustr + pTopic->aTitle + u"]("_ustr + topicHref(pTopic->aId)
                           + u")"_ustr);
            }
            aMd.append(u"\n"_ustr);
        }
    }

    bool bAssetsOk = false;
    WriteProjectAssets(rContext, aDir, bAssetsOk);
    if (!bAssetsOk)
    {
        rError = u"Cannot write the Markdown output"_ustr;
        return false;
    }
    if (!WriteUtf8File(rFileUrl, aMd.makeStringAndClear()))
    {
        rError = u"Cannot write the Markdown output"_ustr;
        return false;
    }
    return true;
}

bool ExportEpubFile(const ExportContext& rContext, const OUString& rFileUrl, OUString& rError)
{
    const GuideProject& rProject = rContext.rProject;
    const GuideProjectSettings& rSettings = rProject.Settings();
    const OUString aTitle = rProject.ProjectTitle();
    const OUString aLang = rSettings.aLanguage.isEmpty() ? u"en"_ustr : rSettings.aLanguage;
    const KeywordIndex aIndex = BuildKeywordIndex(rContext);

    std::vector<ZipEntry> aEntries;
    aEntries.push_back({ OString("mimetype"), OString("application/epub+zip"), true });
    aEntries.push_back(
        { OString("META-INF/container.xml"),
          OString("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                  "<container version=\"1.0\" "
                  "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
                  "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
                  "media-type=\"application/oebps-package+xml\"/></rootfiles></container>\n"),
          false });

    OUString aManifest;
    OUString aSpine;
    aManifest += u"<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" "
                 "properties=\"nav\"/>\n"_ustr;
    aManifest += u"<item id=\"css\" href=\"style.css\" media-type=\"text/css\"/>\n"_ustr;

    auto addEntry = [&](const OUString& rName, const OUString& rText, bool bStore = false)
    {
        aEntries.push_back({ OUStringToOString(rName, RTL_TEXTENCODING_UTF8),
                             OUStringToOString(rText, RTL_TEXTENCODING_UTF8), bStore });
    };

    for (const GuideTopic* pTopic : rContext.rOrder)
    {
        const OUString aName = SafeFileName(pTopic->aId) + u".xhtml"_ustr;
        OUString aFragment = XhtmlFragment(rContext.rBodies.at(pTopic->aId));
        if (!BodyStartsWithH1(rContext.rBodies.at(pTopic->aId)))
            aFragment = u"<h1>"_ustr + EscapeHtmlText(pTopic->aTitle) + u"</h1>"_ustr + aFragment;
        addEntry(u"OEBPS/"_ustr + aName, XhtmlPage(pTopic->aTitle, aFragment, aLang));
        const OUString aId = u"t-"_ustr + SafeFileName(pTopic->aId);
        aManifest += u"<item id=\""_ustr + aId + u"\" href=\""_ustr + aName
                     + u"\" media-type=\"application/xhtml+xml\"/>\n"_ustr;
        aSpine += u"<itemref idref=\""_ustr + aId + u"\"/>\n"_ustr;
    }
    if (!aIndex.empty())
    {
        auto href = [](const OUString& rId) -> OUString
        { return SafeFileName(rId) + u".xhtml"_ustr; };
        const OUString aTermsBody
            = u"<h1>Subject Index</h1>"_ustr + BuildSubjectIndexHtml(rContext, href);
        addEntry(u"OEBPS/terms.xhtml"_ustr,
                 XhtmlPage(u"Subject Index"_ustr, XhtmlFragment(aTermsBody), aLang));
        aManifest += u"<item id=\"terms\" href=\"terms.xhtml\" "
                     "media-type=\"application/xhtml+xml\"/>\n"_ustr;
        aSpine += u"<itemref idref=\"terms\"/>\n"_ustr;
    }

    const TopicChildren aTopicChildren = BuildTopicChildren(rContext);
    std::function<OUString(const OUString&)> navLevel = [&](const OUString& rParent) -> OUString
    {
        auto itChildren = aTopicChildren.find(rParent);
        if (itChildren == aTopicChildren.end())
            return OUString();
        OUString aItems;
        for (const GuideTopic* pTopic : itChildren->second)
        {
            aItems += u"<li><a href=\""_ustr + SafeFileName(pTopic->aId) + u".xhtml\">"_ustr
                      + EscapeHtmlText(pTopic->aTitle) + u"</a>"_ustr;
            const OUString aChildren = navLevel(pTopic->aId);
            if (!aChildren.isEmpty())
                aItems += u"<ol>"_ustr + aChildren + u"</ol>"_ustr;
            aItems += u"</li>"_ustr;
        }
        return aItems;
    };
    OUString aNavItems = navLevel(OUString());
    if (!aIndex.empty())
        aNavItems += u"<li><a href=\"terms.xhtml\">Subject Index</a></li>"_ustr;
    const OUString aNavBody = u"<nav epub:type=\"toc\" id=\"toc\"><h1>Contents</h1><ol>"_ustr
                              + aNavItems + u"</ol></nav>"_ustr;
    const OUString aNavPage
        = u"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!DOCTYPE html>\n"
          "<html xmlns=\"http://www.w3.org/1999/xhtml\" "
          "xmlns:epub=\"http://www.idpf.org/2007/ops\" xml:lang=\""_ustr
          + EscapeHtmlText(aLang) + u"\" lang=\""_ustr + EscapeHtmlText(aLang)
          + u"\"><head><meta charset=\"utf-8\"/><title>Contents</title></head><body>"_ustr
          + aNavBody + u"</body></html>\n"_ustr;
    addEntry(u"OEBPS/nav.xhtml"_ustr, aNavPage);
    addEntry(u"OEBPS/style.css"_ustr, EpubStyle());

    sal_Int32 nAssetId = 0;
    for (const auto& [rName, rData] : rProject.Assets())
    {
        const OUString aZipName = u"OEBPS/"_ustr + rName;
        aEntries.push_back({ OUStringToOString(aZipName, RTL_TEXTENCODING_UTF8), rData, false });
        const OUString aId = u"asset-"_ustr + OUString::number(++nAssetId);
        aManifest += u"<item id=\""_ustr + aId + u"\" href=\""_ustr + EscapeHtmlText(rName)
                     + u"\" media-type=\""_ustr + MediaTypeForPath(rName) + u"\"/>\n"_ustr;
    }

    OUString aOpf = u"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                    "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"3.0\" "
                    "unique-identifier=\"bookid\" xml:lang=\""_ustr
                    + EscapeHtmlText(aLang)
                    + u"\">\n<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n"
                      "<dc:identifier id=\"bookid\">"_ustr
                    + UniqueBookId(rProject) + u"</dc:identifier>\n<dc:title>"_ustr
                    + EscapeHtmlText(aTitle) + u"</dc:title>\n<dc:language>"_ustr
                    + EscapeHtmlText(aLang) + u"</dc:language>\n";
    if (!rSettings.aAuthor.isEmpty())
        aOpf += u"<dc:creator>"_ustr + EscapeHtmlText(rSettings.aAuthor) + u"</dc:creator>\n"_ustr;
    aOpf += u"<meta property=\"dcterms:modified\">"_ustr + CurrentUtcTimestamp()
            + u"</meta>\n</metadata>\n<manifest>\n"_ustr + aManifest
            + u"</manifest>\n<spine>\n"_ustr + aSpine + u"</spine>\n</package>\n"_ustr;
    addEntry(u"OEBPS/content.opf"_ustr, aOpf);

    OString aZip;
    if (!WriteZip(aEntries, aZip, rError))
    {
        if (rError.isEmpty())
            rError = u"Cannot write the EPUB file"_ustr;
        return false;
    }
    const sal_Int32 nSlash = rFileUrl.lastIndexOf('/');
    if (nSlash > 0)
        osl::Directory::createPath(rFileUrl.copy(0, nSlash));
    if (!WriteBytesFile(rFileUrl, aZip))
    {
        rError = u"Cannot write the EPUB file"_ustr;
        return false;
    }
    return true;
}

bool ExportDocumentFile(const ExportContext& rContext, const OUString& rFileUrl,
                        ExportFormat eFormat, OUString& rError)
{
    const OUString aFilter = eFormat == ExportFormat::Odt ? u"writer8"_ustr
                             : eFormat == ExportFormat::Docx ? u"MS Word 2007 XML"_ustr
                                                             : u"writer_pdf_Export"_ustr;
    utl::TempFileNamed aTemp(nullptr, true);
    if (!aTemp.IsValid())
    {
        rError = u"Cannot create temporary files"_ustr;
        return false;
    }
    aTemp.EnableKillingFile(true);
    const OUString aDir = aTemp.GetURL();
    bool bAssetsOk = false;
    WriteProjectAssets(rContext, aDir, bAssetsOk);
    if (!bAssetsOk)
    {
        rError = u"Cannot write temporary files"_ustr;
        return false;
    }
    const OUString aHtmlUrl = aDir + u"/content.html"_ustr;
    if (!WriteUtf8File(aHtmlUrl, BuildDocumentHtml(rContext, rContext.rOrder.size() > 1)))
    {
        rError = u"Cannot write temporary files"_ustr;
        return false;
    }
    return StoreWithWriter(rContext, aHtmlUrl, rFileUrl, aFilter, rError);
}

OUString SanitizeIdentifier(const OUString& rText)
{
    OUStringBuffer aOut;
    for (sal_Int32 i = 0; i < rText.getLength(); ++i)
    {
        const sal_Unicode c = rText[i];
        if ((c >= u'a' && c <= u'z') || (c >= u'0' && c <= u'9'))
            aOut.append(c);
        else if (c >= u'A' && c <= u'Z')
            aOut.append(static_cast<sal_Unicode>(c - u'A' + u'a'));
        else if (c == u' ' || c == u'-' || c == u'_')
            aOut.append(u'-');
    }
    OUString aResult = aOut.makeStringAndClear();
    if (aResult.isEmpty())
        aResult = u"manual"_ustr;
    return aResult;
}

bool ExportQtHelpFile(const ExportContext& rContext, const OUString& rFileUrl, OUString& rError)
{
    utl::TempFileNamed aTemp(nullptr, true);
    if (!aTemp.IsValid())
    {
        rError = u"Cannot create temporary files"_ustr;
        return false;
    }
    aTemp.EnableKillingFile(true);
    const OUString aDir = aTemp.GetURL();
    const OUString aIndexUrl = aDir + u"/index.html"_ustr;
    if (!ExportHtmlFiles(rContext, aIndexUrl, false, rError))
        return false;

    const OUString aNamespace
        = u"org.librestudio.guide."_ustr + SanitizeIdentifier(rContext.rProject.ProjectTitle());
    OUString aToc;
    const TopicChildren aTopicChildren = BuildTopicChildren(rContext);
    std::function<void(const OUString&)> tocLevel = [&](const OUString& rParent)
    {
        auto itChildren = aTopicChildren.find(rParent);
        if (itChildren == aTopicChildren.end())
            return;
        for (const GuideTopic* pTopic : itChildren->second)
        {
            aToc += u"<section title=\""_ustr + EscapeHtmlText(pTopic->aTitle) + u"\" ref=\""_ustr
                    + SafeFileName(pTopic->aId) + u".html\">"_ustr;
            tocLevel(pTopic->aId);
            aToc += u"</section>"_ustr;
        }
    };
    tocLevel(OUString());

    const KeywordIndex aIndex = BuildKeywordIndex(rContext);
    OUString aKeywords;
    sal_Int32 nKeywordId = 0;
    for (const auto& rItem : aIndex)
    {
        const auto& rEntry = rItem.second;
        if (rEntry.second.empty())
            continue;
        const GuideTopic* pTopic = rEntry.second.front();
        aKeywords += u"<keyword name=\""_ustr + EscapeHtmlText(rEntry.first) + u"\" id=\"kw-"_ustr
                     + OUString::number(++nKeywordId) + u"\" ref=\""_ustr
                     + SafeFileName(pTopic->aId) + u".html\"/>"_ustr;
    }

    OUString aFiles = u"<file>index.html</file><file>terms.html</file>"
                      "<file>style.css</file><file>search.js</file><file>search-index.js</file>"_ustr;
    for (const GuideTopic* pTopic : rContext.rOrder)
        aFiles += u"<file>"_ustr + SafeFileName(pTopic->aId) + u".html</file>"_ustr;
    for (const auto& [rName, rData] : rContext.rProject.Assets())
        aFiles += u"<file>"_ustr + EscapeHtmlText(rName) + u"</file>"_ustr;

    OUString aQhp;
    aQhp += u"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<QtHelpProject version=\"1.0\">\n"_ustr;
    aQhp += u"<namespace>"_ustr + aNamespace + u"</namespace>\n<virtualFolder>doc</virtualFolder>\n"_ustr;
    aQhp += u"<filterSection>\n<toc>"_ustr + aToc + u"</toc>\n"_ustr;
    if (!aKeywords.isEmpty())
        aQhp += u"<keywords>"_ustr + aKeywords + u"</keywords>\n"_ustr;
    aQhp += u"<files>"_ustr + aFiles + u"</files>\n</filterSection>\n</QtHelpProject>\n"_ustr;

    const OUString aQhpUrl = aDir + u"/guide.qhp"_ustr;
    if (!WriteUtf8File(aQhpUrl, aQhp))
    {
        rError = u"Cannot write the help project"_ustr;
        return false;
    }
    const OUString aProgram = FindProgramInPath(u"qhelpgenerator"_ustr);
    if (aProgram.isEmpty())
    {
        rError = u"qhelpgenerator was not found; install Qt Help tools"_ustr;
        return false;
    }
    OUString aQhpPath;
    OUString aQchPath;
    if (osl::FileBase::getSystemPathFromFileURL(aQhpUrl, aQhpPath) != osl::FileBase::E_None
        || osl::FileBase::getSystemPathFromFileURL(rFileUrl, aQchPath) != osl::FileBase::E_None)
    {
        rError = u"Cannot resolve the output path"_ustr;
        return false;
    }
    const sal_Int32 nSlash = rFileUrl.lastIndexOf('/');
    if (nSlash > 0)
        osl::Directory::createPath(rFileUrl.copy(0, nSlash));
    if (!RunProgram(aProgram, { aQhpPath, u"-o"_ustr, aQchPath }, rError))
        return false;
    if (!FileExists(rFileUrl))
    {
        rError = u"The help compiler failed"_ustr;
        return false;
    }
    return true;
}

bool ConvertWithWriter(const OUString& rInUrl, const OUString& rOutUrl,
                       const OUString& rStoreFilter, OUString& rError)
{
    uno::Reference<lang::XComponent> xDoc;
    if (!LoadDocumentWithWriter(rInUrl, OUString(), OUString(), OUString(), xDoc, rError))
        return false;
    try
    {
        const sal_Int32 nSlash = rOutUrl.lastIndexOf('/');
        if (nSlash > 0)
            osl::Directory::createPath(rOutUrl.copy(0, nSlash));
        uno::Reference<frame::XStorable> xStorable(xDoc, uno::UNO_QUERY);
        if (!xStorable.is())
        {
            xDoc->dispose();
            rError = u"Cannot store the document"_ustr;
            return false;
        }
        const auto aStoreArgs = MakeArgs({ { "FilterName", uno::Any(rStoreFilter) },
                                           { "Overwrite", uno::Any(true) } });
        xStorable->storeToURL(rOutUrl, aStoreArgs);
        xDoc->dispose();
        return true;
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("guide", "Writer document conversion failed: " << rException.Message);
        try
        {
            xDoc->dispose();
        }
        catch (const uno::Exception&)
        {
        }
        rError = u"Cannot store the document"_ustr;
        return false;
    }
}

bool PrintDocument(const ExportContext& rContext, OUString& rError)
{
    utl::TempFileNamed aTemp(nullptr, true);
    if (!aTemp.IsValid())
    {
        rError = u"Cannot create temporary files"_ustr;
        return false;
    }
    aTemp.EnableKillingFile(true);
    const OUString aDir = aTemp.GetURL();
    bool bAssetsOk = false;
    WriteProjectAssets(rContext, aDir, bAssetsOk);
    if (!bAssetsOk)
    {
        rError = u"Cannot write temporary files"_ustr;
        return false;
    }
    const OUString aHtmlUrl = aDir + u"/content.html"_ustr;
    if (!WriteUtf8File(aHtmlUrl, BuildDocumentHtml(rContext, rContext.rOrder.size() > 1)))
    {
        rError = u"Cannot write temporary files"_ustr;
        return false;
    }
    uno::Reference<lang::XComponent> xDoc;
    if (!LoadHtmlWithWriter(aHtmlUrl, rContext.rProject.ProjectTitle(),
                            rContext.rProject.Settings().aAuthor, xDoc, rError))
        return false;
    try
    {
        uno::Reference<frame::XModel> xModel(xDoc, uno::UNO_QUERY);
        uno::Reference<frame::XController> xController
            = xModel.is() ? xModel->getCurrentController() : nullptr;
        uno::Reference<frame::XFrame> xFrame = xController.is() ? xController->getFrame() : nullptr;
        if (!xFrame.is())
        {
            xDoc->dispose();
            rError = u"Cannot print the document"_ustr;
            return false;
        }
        uno::Reference<frame::XDispatchHelper> xHelper
            = frame::DispatchHelper::create(comphelper::getProcessComponentContext());
        uno::Reference<frame::XDispatchProvider> xProvider(xFrame, uno::UNO_QUERY);
        xHelper->executeDispatch(xProvider, u".uno:Print"_ustr, u""_ustr, 0,
                                 uno::Sequence<beans::PropertyValue>());
        xDoc->dispose();
        return true;
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("guide", "printing failed: " << rException.Message);
        try
        {
            xDoc->dispose();
        }
        catch (const uno::Exception&)
        {
        }
        rError = u"Cannot print the document"_ustr;
        return false;
    }
}
}
