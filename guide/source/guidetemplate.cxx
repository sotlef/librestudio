/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "guidetemplate.hxx"

#include <rtl/ustrbuf.hxx>

#include <algorithm>

namespace guide
{
namespace
{
bool LookupVariable(const OUString& rKey, const GuideProject& rProject, const GuideTopic& rTopic,
                    OUString& rValue)
{
    const OUString aKey = rKey.trim().toAsciiLowerCase();
    const GuideProjectSettings& rSettings = rProject.Settings();
    if (aKey == u"project.title")
        rValue = rProject.ProjectTitle();
    else if (aKey == u"project.version")
        rValue = rSettings.aVersion;
    else if (aKey == u"project.author")
        rValue = rSettings.aAuthor;
    else if (aKey == u"project.language")
        rValue = rSettings.aLanguage;
    else if (aKey == u"project.starttopic")
        rValue = rSettings.aStartTopic;
    else if (aKey == u"project.template")
        rValue = rSettings.aTemplate;
    else if (aKey == u"topic.title")
        rValue = rTopic.aTitle;
    else if (aKey == u"topic.id")
        rValue = rTopic.aId;
    else if (aKey == u"topic.keywords")
        rValue = rTopic.aKeywords;
    else if (aKey == u"topic.description")
        rValue = rTopic.aDescription;
    else if (aKey == u"topic.parent")
        rValue = rTopic.aParent;
    else if (aKey == u"topic.status")
        rValue = rTopic.eStatus == TopicStatus::Done ? u"done"_ustr : u"draft"_ustr;
    else if (aKey == u"topic.excluded")
        rValue = rTopic.bExcluded ? u"true"_ustr : u"false"_ustr;
    else
        return false;
    return true;
}

OUString DefaultVariable(const OUString& rKey, const GuideProject& rProject, const GuideTopic& rTopic)
{
    OUString aValue;
    if (LookupVariable(rKey, rProject, rTopic, aValue))
        return aValue;
    return u"{{"_ustr + rKey + u"}}"_ustr;
}

OUString StripBraces(const OUString& rToken)
{
    OUString aToken = rToken.trim();
    if (aToken.startsWith(u"{{"_ustr) && aToken.endsWith(u"}}"_ustr)
        && aToken.getLength() >= 4)
        aToken = aToken.copy(2, aToken.getLength() - 4).trim();
    return aToken;
}

bool IsTruthy(const OUString& rValue)
{
    const OUString aValue = rValue.trim().toAsciiLowerCase();
    return !aValue.isEmpty() && aValue != u"false" && aValue != u"0" && aValue != u"no";
}

bool EvaluateCondition(const OUString& rCondition, const GuideProject& rProject,
                       const GuideTopic& rTopic)
{
    OUString aCond = rCondition.trim();
    bool bNegate = false;
    if (aCond.startsWith(u"!"_ustr))
    {
        bNegate = !bNegate;
        aCond = aCond.copy(1).trim();
    }
    else if (aCond.startsWithIgnoreAsciiCase(u"not "_ustr))
    {
        bNegate = !bNegate;
        aCond = aCond.copy(4).trim();
    }
    OUString aOperator;
    sal_Int32 nOpPos = aCond.indexOf(u"!="_ustr);
    if (nOpPos >= 0)
        aOperator = u"!="_ustr;
    else
    {
        nOpPos = aCond.indexOf(u"=="_ustr);
        if (nOpPos >= 0)
            aOperator = u"=="_ustr;
        else
        {
            nOpPos = aCond.indexOf(u'=');
            if (nOpPos >= 0)
                aOperator = u"="_ustr;
        }
    }
    bool bResult = false;
    if (nOpPos >= 0)
    {
        const OUString aLeft = StripBraces(aCond.copy(0, nOpPos));
        const OUString aRight = StripBraces(aCond.copy(nOpPos + aOperator.getLength()));
        OUString aValue;
        const bool bKnown = LookupVariable(aLeft, rProject, rTopic, aValue);
        if (bKnown)
        {
            const bool bEqual = aValue.trim().toAsciiLowerCase()
                                == aRight.trim().toAsciiLowerCase();
            bResult = aOperator == u"!="_ustr ? !bEqual : bEqual;
        }
    }
    else
    {
        OUString aValue;
        if (LookupVariable(StripBraces(aCond), rProject, rTopic, aValue))
            bResult = IsTruthy(aValue);
    }
    return bNegate ? !bResult : bResult;
}

struct Frame
{
    bool bParentActive = true;
    bool bCondition = true;
    bool bInElse = false;
    OUStringBuffer aThen;
    OUStringBuffer aElse;
};

void AppendFrame(Frame& rFrame, const OUString& rText)
{
    if (rFrame.bInElse)
        rFrame.aElse.append(rText);
    else
        rFrame.aThen.append(rText);
}
}

std::vector<TopicTemplate> BuiltinTopicTemplates()
{
    std::vector<TopicTemplate> aTemplates;
    aTemplates.push_back(
        { u"article"_ustr, u"Article"_ustr, u"New Article"_ustr,
          u"## Overview\n\nDescribe the subject of this article.\n\n## Details\n\nAdd the details "
          "here.\n\n## Related Topics\n\n- \n"_ustr });
    aTemplates.push_back({ u"faq"_ustr, u"FAQ"_ustr, u"New FAQ"_ustr,
                           u"## Question\n\nAnswer the question here.\n\n## Question\n\nAnswer "
                           "the question here.\n"_ustr });
    aTemplates.push_back(
        { u"howto"_ustr, u"How-To"_ustr, u"New How-To"_ustr,
          u"## Goal\n\nState what the reader will accomplish.\n\n## Steps\n\n1. First step\n2. "
          "Second step\n3. Third step\n\n## Result\n\nDescribe the expected result.\n"_ustr });
    aTemplates.push_back(
        { u"reference"_ustr, u"Reference"_ustr, u"New Reference"_ustr,
          u"## Summary\n\nSummarize the reference topic.\n\n## Syntax\n\n```\n\n```\n\n## "
          "Parameters\n\n- **name** — description\n\n## Examples\n\nAdd an example.\n"_ustr });
    return aTemplates;
}

OUString ExpandTemplateText(const OUString& rText, const GuideProject& rProject,
                            const GuideTopic& rTopic)
{
    std::vector<Frame> aStack;
    aStack.push_back(Frame());
    sal_Int32 nPos = 0;
    const sal_Int32 nLen = rText.getLength();
    auto currentActive = [&]() -> bool
    {
        const Frame& rTop = aStack.back();
        if (aStack.size() == 1)
            return true;
        return rTop.bParentActive && (rTop.bInElse ? !rTop.bCondition : rTop.bCondition);
    };
    while (nPos < nLen)
    {
        const sal_Int32 nOpen = rText.indexOf(u"{{"_ustr, nPos);
        if (nOpen < 0)
        {
            AppendFrame(aStack.back(), OUString(rText.subView(nPos)));
            break;
        }
        if (nOpen > nPos)
            AppendFrame(aStack.back(), rText.copy(nPos, nOpen - nPos));
        const sal_Int32 nClose = rText.indexOf(u"}}"_ustr, nOpen + 2);
        if (nClose < 0)
        {
            AppendFrame(aStack.back(), OUString(rText.subView(nOpen)));
            break;
        }
        const OUString aTag = rText.copy(nOpen + 2, nClose - nOpen - 2).trim();
        if (aTag.startsWithIgnoreAsciiCase(u"#if "_ustr)
            || aTag.startsWithIgnoreAsciiCase(u"#unless "_ustr))
        {
            const bool bUnless = aTag.startsWithIgnoreAsciiCase(u"#unless "_ustr);
            const OUString aCondition = aTag.copy(bUnless ? 8 : 4).trim();
            bool bCondition
                = currentActive() ? EvaluateCondition(aCondition, rProject, rTopic) : false;
            if (bUnless)
                bCondition = !bCondition;
            Frame aFrame;
            aFrame.bParentActive = currentActive();
            aFrame.bCondition = bCondition;
            aStack.push_back(std::move(aFrame));
        }
        else if (aTag.equalsIgnoreAsciiCase(u"else"_ustr)
                 || aTag.equalsIgnoreAsciiCase(u"#else"_ustr))
        {
            if (aStack.size() > 1)
                aStack.back().bInElse = true;
            else
                AppendFrame(aStack.back(), rText.copy(nOpen, nClose + 2 - nOpen));
        }
        else if (aTag.equalsIgnoreAsciiCase(u"/if"_ustr)
                 || aTag.equalsIgnoreAsciiCase(u"/unless"_ustr))
        {
            if (aStack.size() > 1)
            {
                Frame aFinished = std::move(aStack.back());
                aStack.pop_back();
                OUString aOutput = aFinished.bCondition ? aFinished.aThen.makeStringAndClear()
                                                        : aFinished.aElse.makeStringAndClear();
                AppendFrame(aStack.back(), aOutput);
            }
        }
        else if (aTag.startsWith(u"#"_ustr) || aTag.startsWith(u"/"_ustr))
        {
            AppendFrame(aStack.back(), rText.copy(nOpen, nClose + 2 - nOpen));
        }
        else if (currentActive())
        {
            AppendFrame(aStack.back(), DefaultVariable(aTag, rProject, rTopic));
        }
        nPos = nClose + 2;
    }
    while (aStack.size() > 1)
    {
        Frame aFinished = std::move(aStack.back());
        aStack.pop_back();
        OUString aOutput = aFinished.bCondition ? aFinished.aThen.makeStringAndClear()
                                                : aFinished.aElse.makeStringAndClear();
        AppendFrame(aStack.back(), aOutput);
    }
    return aStack.front().aThen.makeStringAndClear();
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
