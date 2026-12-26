/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#pragma once

#include "guideproject.hxx"

#include <vector>

namespace guide
{
struct TopicTemplate
{
    OUString aId;
    OUString aName;
    OUString aTitle;
    OUString aContent;
};

std::vector<TopicTemplate> BuiltinTopicTemplates();
OUString ExpandTemplateText(const OUString& rText, const GuideProject& rProject,
                            const GuideTopic& rTopic);
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab: */
