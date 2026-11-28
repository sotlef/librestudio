/* -*- Mode: C++; tab-width: 4; indent-tabs-mode: nil; c-basic-offset: 4 -*- */
/*
 * This file is part of the LibreStudio project.
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 */

#include "macromanager.hxx"

#include "store.hxx"

#include <com/sun/star/beans/XPropertySet.hpp>
#include <com/sun/star/frame/DispatchHelper.hpp>
#include <com/sun/star/frame/DispatchRecorderSupplier.hpp>
#include <com/sun/star/frame/FrameSearchFlag.hpp>
#include <com/sun/star/frame/XDispatchHelper.hpp>
#include <com/sun/star/frame/XDispatchProvider.hpp>
#include <com/sun/star/frame/XFrame.hpp>
#include <com/sun/star/uno/Exception.hpp>
#include <com/sun/star/util/URLTransformer.hpp>
#include <com/sun/star/util/XURLTransformer.hpp>
#include <comphelper/processfactory.hxx>
#include <cppuhelper/implbase.hxx>
#include <osl/file.hxx>
#include <rtl/ustrbuf.hxx>
#include <rtl/ustring.hxx>
#include <sal/log.hxx>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <algorithm>
#include <sstream>
#include <utility>

#include <sfx2/frame.hxx>
#include <sfx2/viewfrm.hxx>

using namespace css;

namespace scribe
{
namespace
{
namespace pt = boost::property_tree;

constexpr char MacrosFormat[] = "librestudio-scribe-macros";
constexpr char MacrosVersion[] = "1";

OUString MacrosUrl()
{
    const OUString aDir = ScribeDirectory();
    return aDir.isEmpty() ? OUString() : aDir + "/macros.json";
}

OString Utf8(const OUString& rText)
{
    return OUStringToOString(rText, RTL_TEXTENCODING_UTF8);
}

OUString FromUtf8(const std::string& rText) { return OUString::fromUtf8(rText.c_str()); }

/// A command argument as macros.json holds it: the type it was written as and
/// the text of it, so that a file says what is in it.  Types that are not here
/// are not written out rather than written out as something they are not -- a
/// macro's arguments are the kind a command line and a menu carry, and anything
/// else is not worth inventing a spelling for.
bool EncodeValue(const uno::Any& rAny, OString& rType, OUString& rValue)
{
    // The value is read out as each type in turn rather than by asking the Any
    // which type class it holds: extraction answers false for a type the Any is
    // not, and that is the one question that is spelled the same way everywhere.
    OUString aText;
    if (rAny >>= aText)
    {
        rType = "string";
        rValue = aText;
        return true;
    }
    bool b = false;
    if (rAny >>= b)
    {
        rType = "bool";
        rValue = b ? u"true"_ustr : u"false"_ustr;
        return true;
    }
    sal_Int16 nShort = 0;
    if (rAny >>= nShort)
    {
        rType = "short";
        rValue = OUString::number(nShort);
        return true;
    }
    sal_uInt16 nUShort = 0;
    if (rAny >>= nUShort)
    {
        rType = "ushort";
        rValue = OUString::number(nUShort);
        return true;
    }
    sal_Int32 nLong = 0;
    if (rAny >>= nLong)
    {
        rType = "long";
        rValue = OUString::number(nLong);
        return true;
    }
    sal_uInt32 nULong = 0;
    if (rAny >>= nULong)
    {
        rType = "ulong";
        rValue = OUString::number(nULong);
        return true;
    }
    sal_Int64 nHyper = 0;
    if (rAny >>= nHyper)
    {
        rType = "hyper";
        rValue = OUString::number(nHyper);
        return true;
    }
    double nDouble = 0;
    if (rAny >>= nDouble)
    {
        rType = "double";
        rValue = OUString::number(nDouble);
        return true;
    }
    return false;
}

bool DecodeValue(const OString& rType, const OUString& rText, uno::Any& rAny)
{
    if (rType == "bool")
        rAny <<= rText == "true";
    else if (rType == "short")
        rAny <<= sal_Int16(rText.toInt32());
    else if (rType == "ushort")
        rAny <<= sal_uInt16(rText.toInt32());
    else if (rType == "long")
        rAny <<= rText.toInt32();
    else if (rType == "ulong")
        rAny <<= sal_uInt32(rText.toInt64());
    else if (rType == "hyper")
        rAny <<= rText.toInt64();
    else if (rType == "double")
        rAny <<= rText.toDouble();
    else if (rType == "string")
        rAny <<= rText;
    else
        return false;
    return true;
}

/// What the frame's dispatcher talks to while a macro is being recorded.  sfx2
/// holds one recorder per frame and calls it for every slot it is about to run
/// that the slot table does not mark NoRecord (sfx2/source/control/request.cxx:358
/// is the call); which ones come is therefore the slot table's business, and the
/// reason a dialog-asking command is marked there rather than filtered here.
class ScribeRecorder final : public cppu::WeakImplHelper<frame::XDispatchRecorder>
{
public:
    // XDispatchRecorder
    void SAL_CALL startRecording(const uno::Reference<frame::XFrame>&) override
    {
        // Nothing of ours starts and stops: Scribe's own command does it, because
        // it is the command that has to tell the user what it did.
    }
    void SAL_CALL endRecording() override {}
    void SAL_CALL
    recordDispatch(const util::URL& rURL,
                   const uno::Sequence<beans::PropertyValue>& rArgs) override
    {
        MacroManager::Get().NoteDispatch(rURL, rArgs);
    }
    void SAL_CALL
    recordDispatchAsComment(const util::URL&, const uno::Sequence<beans::PropertyValue>&) override
    {
        // A command that failed is not part of a macro: playing one back would
        // only fail again, and the user would have no idea which of its steps
        // had never worked in the first place.
    }
    OUString SAL_CALL getRecordedMacro() override { return MacroManager::Get().RecordedAsText(); }
};

/// The holder the frame's property asks for is the framework's own
/// (com.sun.star.frame.DispatchRecorderSupplier, framework/source/recording/
/// dispatchrecordersupplier.cxx): it owns the recorder, answers sfx2's
/// getDispatchRecorder(), and does the dispatch-and-record one-stop a recorded
/// dispatch needs.  Writing a supplier of our own would only be less of it.
}

MacroManager::MacroManager() = default;
MacroManager::~MacroManager() = default;

MacroManager& MacroManager::Get()
{
    // Deliberately never destroyed: a recording is a fact about the running
    // application, and the recorder behind the frame's property is a UNO object
    // the frame may call at any point until it goes away itself.  Same reason
    // RunManager's singleton is left alone (source/runmanager.hxx).
    static MacroManager* pSingleton = new MacroManager;
    return *pSingleton;
}

bool MacroManager::StartRecording(SfxViewFrame& rFrame)
{
    if (mbRecording || mbPlaying)
        return false;

    if (!mxRecorder.is())
    {
        mxSupplier = frame::DispatchRecorderSupplier::create(
            comphelper::getProcessComponentContext());
        if (!mxSupplier.is())
            return false; // a build with the framework's recorder service missing
        mxRecorder.set(new ScribeRecorder);
        mxSupplier->setDispatchRecorder(mxRecorder);
    }

    // The frame hands the supplier to its own dispatcher, which is where sfx2
    // looks for a recorder before it calls a slot.  This is the office's own
    // mechanism rather than a hook of ours on purpose: it is the one place every
    // command passes through, whether it came from the menu, the toolbar, a key
    // or the API -- and it leaves the editor (code::CodeEditView) alone.
    uno::Reference<beans::XPropertySet> xSet(rFrame.GetFrame().GetFrameInterface(),
                                             uno::UNO_QUERY);
    if (!xSet.is())
        return false;
    try
    {
        // The name is the one sfx2 reads back before every slot call
        // (sfx2/source/control/dispatch.cxx:235) and the one the frame's own
        // property table declares (framework/source/services/frame.cxx:518).
        xSet->setPropertyValue(u"DispatchRecorderSupplier"_ustr, uno::Any(mxSupplier));
    }
    catch (const uno::Exception& rException)
    {
        SAL_WARN("scribe", "cannot install the macro recorder: " << rException.Message);
        return false;
    }

    maRecording.clear();
    mbRecording = true;
    return true;
}

sal_Int32 MacroManager::StopRecording()
{
    mbRecording = false;
    maLast = std::move(maRecording);
    maRecording.clear();
    return sal_Int32(maLast.size());
}

void MacroManager::NoteDispatch(
    const util::URL& rURL, const uno::Sequence<beans::PropertyValue>& rArgs)
{
    if (!mbRecording || mbPlaying)
        return;

    MacroStep aStep;
    aStep.aCommand = rURL.Complete;
    if (aStep.aCommand.isEmpty())
        return;
    for (const beans::PropertyValue& rArg : rArgs)
    {
        OString aType;
        OUString aText;
        if (!EncodeValue(rArg.Value, aType, aText))
        {
            // The command still gets recorded, with the arguments a macro can
            // ask it with again.  Dropping the whole step for one argument no
            // file format has a name for would lose the thing the user watched
            // the editor do.
            SAL_WARN("scribe",
                     "macro: argument " << rArg.Name << " of " << rURL.Complete
                                        << " is a type macros.json has no name for");
            continue;
        }
        uno::Any aValue;
        if (DecodeValue(aType, aText, aValue))
            aStep.aArgs.push_back({ rArg.Name, aValue });
    }
    maRecording.push_back(std::move(aStep));
}

OUString MacroManager::RecordedAsText() const
{
    // The office wants a script; Scribe has commands, so it gets the commands,
    // one per line.  It is also what a macros.json is checked against.
    const std::vector<MacroStep>& rSteps = mbRecording ? maRecording : maLast;
    OUStringBuffer aText;
    for (const MacroStep& rStep : rSteps)
    {
        if (!aText.isEmpty())
            aText.append('\n');
        aText.append(rStep.aCommand);
    }
    return aText.toString();
}

sal_Int32 MacroManager::Play(SfxViewFrame& rFrame, const std::vector<MacroStep>& rSteps,
                             OUString& rError)
{
    if (rSteps.empty() || mbPlaying || mbRecording)
        return 0;

    uno::Reference<frame::XDispatchProvider> xProvider(
        rFrame.GetFrame().GetFrameInterface(), uno::UNO_QUERY);
    if (!xProvider.is())
    {
        rError = u"Scribe's window will not take a command right now."_ustr;
        return 0;
    }

    const uno::Reference<frame::XDispatchHelper> xHelper
        = frame::DispatchHelper::create(comphelper::getProcessComponentContext());

    // Replaying must not record, and must not leave the guard set if a step
    // throws.  The guard is belt-and-braces rather than the only thing keeping a
    // playback out of a recording: a command that comes through DispatchHelper
    // arrives with SynchronMode in its arguments, which is what drops the record
    // bit sfx2 would otherwise act on (sfx2/source/control/unoctitm.cxx:619-632).
    struct PlayingGuard
    {
        bool& mrPlaying;
        explicit PlayingGuard(bool& rPlaying)
            : mrPlaying(rPlaying)
        {
            mrPlaying = true;
        }
        ~PlayingGuard() { mrPlaying = false; }
    } aGuard(mbPlaying);

    uno::Reference<util::XURLTransformer> xTransformer
        = util::URLTransformer::create(comphelper::getProcessComponentContext());

    // AUTO rather than a wider search: the command is asked of the frame the user
    // is standing in, which is the one it came from -- another window answering a
    // step is a different work than the one the user recorded.
    sal_Int32 nPlayed = 0;
    for (const MacroStep& rStep : rSteps)
    {
        util::URL aURL;
        aURL.Complete = rStep.aCommand;
        try
        {
            // Parsed the way sfx2 parsed it on the way in, so that a name the
            // user recorded is the name the frame is asked for.
            xTransformer->parseStrict(aURL);

            std::vector<beans::PropertyValue> aArgs;
            aArgs.reserve(rStep.aArgs.size());
            for (const MacroArg& rArg : rStep.aArgs)
            {
                beans::PropertyValue aProp;
                aProp.Name = rArg.aName;
                aProp.Value = rArg.aValue;
                aArgs.push_back(aProp);
            }

            // Copied into a Sequence rather than built as one: that is the shape
            // the dispatcher's argument list is, and the vector is what made the
            // loop readable.
            uno::Sequence<beans::PropertyValue> aArguments(aArgs.size());
            std::copy(aArgs.begin(), aArgs.end(), aArguments.getArray());

            xHelper->executeDispatch(xProvider, aURL.Complete, OUString(),
                                     frame::FrameSearchFlag::AUTO, aArguments);
        }
        catch (const uno::Exception& rException)
        {
            // Stop where it stopped.  A macro that ran six of its nine steps and
            // said nothing looks like a macro that ran nine.
            rError = rStep.aCommand + u" cannot be run: "_ustr + rException.Message;
            return nPlayed;
        }
        ++nPlayed;
    }
    return nPlayed;
}

const std::vector<Macro>& MacroManager::Macros()
{
    if (!mbLoaded)
        Load();
    return maMacros;
}

bool MacroManager::SaveMacro(const OUString& rName, const std::vector<MacroStep>& rSteps)
{
    if (rName.isEmpty() || rSteps.empty())
        return false;
    Macros();

    bool bReplaced = false;
    for (Macro& rMacro : maMacros)
    {
        if (rMacro.aName != rName)
            continue;
        // Naming a macro that exists replaces it, which is how a user fixes one:
        // two macros of one name could not be told apart in the list anyway.
        rMacro.aSteps = rSteps;
        bReplaced = true;
        break;
    }
    if (!bReplaced)
        maMacros.push_back({ rName, rSteps });
    Save();
    return true;
}

bool MacroManager::RemoveMacro(const OUString& rName)
{
    Macros();
    const size_t nBefore = maMacros.size();
    std::erase_if(maMacros, [&rName](const Macro& rMacro) { return rMacro.aName == rName; });
    if (maMacros.size() == nBefore)
        return false;
    Save();
    return true;
}

void MacroManager::Load()
{
    mbLoaded = true;
    maMacros.clear();

    const OUString aUrl = MacrosUrl();
    OUString aBytes;
    if (aUrl.isEmpty() || !ReadTextFile(aUrl, aBytes))
        return;
    try
    {
        pt::ptree aTree;
        std::istringstream aStream(Utf8(aBytes).getStr());
        pt::read_json(aStream, aTree);
        if (aTree.get<std::string>("format", "") != MacrosFormat
            || aTree.get<std::string>("version", "") != MacrosVersion)
            return;

        if (auto aList = aTree.get_child_optional("macros"))
            for (const auto& rEntry : *aList)
            {
                Macro aMacro;
                aMacro.aName = FromUtf8(rEntry.second.get<std::string>("name", ""));
                if (aMacro.aName.isEmpty())
                    continue;
                if (auto aSteps = rEntry.second.get_child_optional("steps"))
                    for (const auto& rStep : *aSteps)
                    {
                        MacroStep aStep;
                        aStep.aCommand = FromUtf8(rStep.second.get<std::string>("command", ""));
                        if (aStep.aCommand.isEmpty())
                            continue;
                        if (auto aArgs = rStep.second.get_child_optional("args"))
                            for (const auto& rArg : *aArgs)
                            {
                                const OUString aName = FromUtf8(rArg.second.get<std::string>("name", ""));
                                const OString aType
                                    = rArg.second.get<std::string>("type", "").c_str();
                                const OUString aText = FromUtf8(rArg.second.get<std::string>("value", ""));
                                uno::Any aValue;
                                if (DecodeValue(aType, aText, aValue))
                                    aStep.aArgs.push_back({ aName, aValue });
                            }
                        aMacro.aSteps.push_back(std::move(aStep));
                    }
                // A macro with nothing in it is a file that was written by a
                // version that no longer exists, not a macro the user can run.
                if (!aMacro.aSteps.empty())
                    maMacros.push_back(std::move(aMacro));
            }
    }
    catch (const std::exception& rException)
    {
        SAL_WARN("scribe", "unreadable macros " << aUrl << ": " << rException.what());
    }
}

void MacroManager::Save() const
{
    const OUString aUrl = MacrosUrl();
    if (aUrl.isEmpty())
        return;

    pt::ptree aTree;
    aTree.put("format", MacrosFormat);
    aTree.put("version", MacrosVersion);
    pt::ptree aList;
    for (const Macro& rMacro : maMacros)
    {
        pt::ptree aEntry;
        aEntry.put("name", Utf8(rMacro.aName).getStr());
        pt::ptree aSteps;
        for (const MacroStep& rStep : rMacro.aSteps)
        {
            pt::ptree aStepEntry;
            aStepEntry.put("command", Utf8(rStep.aCommand).getStr());
            pt::ptree aArgs;
            for (const MacroArg& rArg : rStep.aArgs)
            {
                OString aType;
                OUString aText;
                if (!EncodeValue(rArg.aValue, aType, aText))
                    continue;
                pt::ptree aArgEntry;
                aArgEntry.put("name", Utf8(rArg.aName).getStr());
                aArgEntry.put("type", aType.getStr());
                aArgEntry.put("value", Utf8(aText).getStr());
                aArgs.push_back({ "", aArgEntry });
            }
            if (!aArgs.empty())
                aStepEntry.put_child("args", aArgs);
            aSteps.push_back({ "", aStepEntry });
        }
        aEntry.put_child("steps", aSteps);
        aList.push_back({ "", aEntry });
    }
    aTree.put_child("macros", aList);

    std::ostringstream aStream;
    pt::write_json(aStream, aTree);
    // Written beside and moved over, the way the session and the launch history
    // are (source/store.cxx): a saved macro is worth more than the half of one a
    // crash part-way through would otherwise leave behind.
    const OUString aTemp = aUrl + ".tmp";
    if (!WriteTextFile(aTemp, OUString::fromUtf8(aStream.str().c_str())))
        return;
    if (osl::File::move(aTemp, aUrl) != osl::FileBase::E_None)
    {
        SAL_WARN("scribe", "cannot write " << aUrl);
        osl::File::remove(aTemp);
    }
}
}

/* vim:set shiftwidth=4 softtabstop=4 expandtab cinoptions=b1,g0,N-s cinkeys+=0=break: */
