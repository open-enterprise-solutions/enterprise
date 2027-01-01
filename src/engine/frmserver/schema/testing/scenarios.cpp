#include "scenarios.h"

#include <algorithm>

#include "backend/appData.h"
#include "backend/metadataApplication.h"
#include "backend/metaCollection/metaRoleObject.h"
#include "backend/metadataScenario.h"
#include "backend/scenarioInfo.h"
#include "backend/session/session.h"
#include "backend/temp/tempStorage.h"
#include "backend/userInfo.h"
#include "core/fileKind.h"
#include "core/picturePredefined.h"
#include "core/serialize/dataBuilder.h"
#include "frmserver/client/clientChildFrame.h"
#include "frmserver/docView/docManager.h"
#include "frmserver/docView/templates/docViewScenarios.h"
#include "core/fileSystem.h"   // ibPathOf - what a file's scenario is called
#include "frmserver/client/clientFrame.h"
#include "frmserver/client/scenarioRuns.h"
#include "protocol/protocolTesting.h"   // ibProtocol::ibSchema::ibScenarios

bool ibSchemaScenarios::AccessRight(const ibSession& session) const
{
	const ibMetaDataApplicationBase* const metaData = session.GetMetaData();
	return metaData != nullptr && metaData->AccessRight_DataAdministration();
}

namespace {

// The file the asked tab was opened from, by its id; empty — the tab is the list's, or none was named.
ibString FileOf(const ibDataNode& args)
{
	const ibClientFrame* const frame = ibClientFrame::GetFrame();   // asked on the session it is of
	const ibClientChildFrame* const tab = frame == nullptr ? nullptr
		: frame->Tab(frame->FindTab(args.GetValue<std::int32_t>(ibProtocol::ibSchema::ibScenarios::Tab)));
	return tab != nullptr ? tab->GetDocument()->GetFilename() : ibString();
}

// A file's scenario, called as the file is and standing in no list; opened by its run: one that does not compile is a line of its own and
// holds no other up.
ibScenarioInfo ReadFile(const ibString& id)
{
	const ibTempFile file(id);
	ibScenarioInfo info;
	info.m_strName = ibTextOf(ibPathOf(file.GetName()).stem());
	file.ReadAll(info.m_data);
	return info;
}

} // namespace

void ibSchemaScenarios::Build(const ibSession& session, const ibDataNode& args, ibDataNode& result) const
{
	ibMetaId place = 0;
	// How the run goes, and nothing else. Asked on the session it is of, as every schema is (ibClientSchema::Build).
	if (args.FindField(ibProtocol::ibSchema::ibScenarios::Known)) {
		const std::shared_ptr<ibScenarioRuns> runs = ibScenarioRuns::Current();
		result.SetValue(ibProtocol::ibSchema::ibScenarios::Run, runs->GetNumber());
		result.SetValue(ibProtocol::ibSchema::ibScenarios::Active, runs->IsActive());
		result.SetValue(ibProtocol::ibSchema::ibScenarios::Left, static_cast<std::int32_t>(runs->GetLeft()));
		ibDataNode& running = result.Child(ibProtocol::ibSchema::ibScenarios::Running);
		for (const ibScenarioRuns::ibRunning& one : runs->GetRunning()) {
			ibDataNode& row = running.AddChild(0, place++);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Scenario, one.m_scenario);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Person, one.m_person);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Name, one.m_test);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Milliseconds, one.GetMilliseconds());
		}
		place = 0;
		ibDataNode& lines = result.Child(ibProtocol::ibSchema::ibScenarios::Lines);
		for (const ibScenarioLine& line : runs->GetLines(args.GetValue<std::int32_t>(ibProtocol::ibSchema::ibScenarios::Known))) {
			ibDataNode& row = lines.AddChild(0, place++);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Scenario, line.m_scenario);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Person, line.m_person);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Name, line.m_test);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Result, static_cast<std::int32_t>(line.m_result));
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Title, line.GetResultText());
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Said, line.m_said);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Output, line.m_output);
			row.SetValue(ibProtocol::ibSchema::ibScenarios::Milliseconds, line.m_milliseconds);
		}
		return;
	}
	ibDataNode& scenarios = result.Child(ibProtocol::ibSchema::ibScenarios::Scenarios);
	if (const ibString file = FileOf(args); !file.IsEmpty())
		scenarios.AddChild(0, place++).SetValue(ibProtocol::ibSchema::ibScenarios::Name, ibTextOf(ibPathOf(ibTempFile(file).GetName()).stem()));
	else for (const ibScenarioInfo::Brief& scenario : ibScenarioInfo::ListAll()) {
		ibDataNode& row = scenarios.AddChild(0, place++);
		row.SetValue(ibProtocol::ibSchema::ibScenarios::Id, scenario.m_strScenarioGuid);
		row.SetValue(ibProtocol::ibSchema::ibScenarios::Name, scenario.m_strName);
		row.SetValue(ibProtocol::ibSchema::ibScenarios::Changed, scenario.m_changed);
	}

	place = 0;
	ibDataNode& users = result.Child(ibProtocol::ibSchema::ibScenarios::Users);
	for (const ibUserInfo::Brief& user : ibUserInfo::ListAll()) {
		ibDataNode& row = users.AddChild(0, place++);
		row.SetValue(ibProtocol::ibSchema::ibScenarios::User, user.m_strUserGuid);
		row.SetValue(ibProtocol::ibSchema::ibScenarios::Name, user.m_strUserName);
		row.SetValue(ibProtocol::ibSchema::ibScenarios::Title, user.m_strUserFullName);
		row.SetValue(ibProtocol::ibSchema::ibScenarios::Current, user.m_strUserGuid == session.GetUserInfo().m_strUserGuid);
	}

	place = 0;
	ibDataNode& roles = result.Child(ibProtocol::ibSchema::ibScenarios::Roles);
	for (const ibValueMetaObjectRole* const role : session.GetMetaData()->GetAnyArrayObject<ibValueMetaObjectRole>(g_metaRoleCLSID)) {
		if (!role->IsAllowed())
			continue;
		ibDataNode& row = roles.AddChild(0, place++);
		row.SetValue(ibProtocol::ibSchema::ibScenarios::Name, role->GetName());
		row.SetValue(ibProtocol::ibSchema::ibScenarios::Title, role->GetSynonym());
	}
}

namespace {

// A scenario that did not read is said by its name; one that did is shut again: only its text was wanted.
void CheckRead(ibMetaDataScenario& opened, bool read, const ibString& name)
{
	if (!read)
		ibBackendException::Error(_("The scenario '%s' could not be opened"), name);
	opened.CloseDatabase(ibRuntimeRequest(forceCloseFlag));
}

// …and one open in its tab, which holds the text as the person has it now: not changed behind their back.
void RefuseOpen(const ibScenarioInfo& info)
{
	if (ibScenarioEditDocument::Find(info.m_strScenarioGuid) != nullptr)
		ibBackendException::Error(_("The scenario '%s' is open - close its tab first"), info.m_strName);
}

} // namespace

std::function<void()> ibSchemaScenarios::Command(const ibSession& session, std::int32_t command,
	const ibDataNode& args, ibProtocol::ibRefusal& refusal, ibString& error) const
{
	using ibCommand = ibProtocol::ibSchema::ibCommand;
	const ibCommand what = static_cast<ibCommand>(command);
	const ibString said = args.GetValue<ibString>(ibProtocol::ibSchema::ibScenarios::Id);
	const ibGuid id = said.IsEmpty() ? ibGuid() : ibGuid(said);
	const ibString file = args.GetValue<ibString>(ibProtocol::ibSchema::ibScenarios::File);

	// A scenario named has to be there.
	ibScenarioInfo info;
	if (id.isValid()) {
		info = ibScenarioInfo::Read(id);
		if (!info.IsOk()) {
			refusal = ibProtocol::ibRefusal::NotFound;
			error = ibT("no such scenario");
			return nullptr;
		}
	}

	if (command == static_cast<std::int32_t>(ibProtocol::ibSchema::ibScenarios::ibCommand::Report))
		return [file]() {
			const std::shared_ptr<ibScenarioRuns> runs = ibScenarioRuns::Current();
			if (file.IsEmpty())
				runs->ShowReport();
			else if (!runs->SaveReport(file))
				ibBackendException::Error(_("The sheet was not written into '%s'"), file);
		};
	if (command == static_cast<std::int32_t>(ibProtocol::ibSchema::ibScenarios::ibCommand::Stop))
		return []() { ibScenarioRuns::Current()->Stop(); };

	switch (what) {
	case ibCommand::Open:
		return id.isValid() ? std::function<void()>([info]() { ibScenarioEditDocument::Show(info); })
			: std::function<void()>([]() { ibScenarioListDocument::Show(); });
	case ibCommand::Create: {
		const ibString name = args.GetValue<ibString>(ibProtocol::ibSchema::ibScenarios::Name).TrimAll();
		return [name]() {
			const std::shared_ptr<ibMetaDataScenario> made = ibMetaData::MakeShared<ibMetaDataScenario>();
			made->GetRootMetaObject()->SetName(name);
			ibScenarioInfo created;   // …refused there without a name, or under another's (ibScenarioInfo::Save)
			created.m_strScenarioGuid = ibGuid(ibGuid::newGuid()).str();
			created.m_strName = name;
			made->SaveToBuffer(created.m_data);
			ibScenarioInfo::Save(created);
			ibScenarioEditDocument::Show(created);
		};
	}
	case ibCommand::Set: {
		const ibString name = args.GetValue<ibString>(ibProtocol::ibSchema::ibScenarios::Name).TrimAll();
		return [info, name]() mutable {
			RefuseOpen(info);
			const std::shared_ptr<ibMetaDataScenario> opened = ibMetaData::MakeShared<ibMetaDataScenario>();
			CheckRead(*opened, opened->LoadFromBuffer(info.m_data, info.m_strName), info.m_strName);
			opened->GetScenario()->SetName(info.m_strName = name);
			opened->SaveToBuffer(info.m_data);
			ibScenarioInfo::Save(info);
		};
	}
	case ibCommand::Load:
		return [file]() {
			const std::shared_ptr<ibMetaDataScenario> opened = ibMetaData::MakeShared<ibMetaDataScenario>();
			CheckRead(*opened, opened->LoadFromTempFile(file), ibTempFile(file).GetName());
			ibScenarioInfo taken;
			taken.m_strName = opened->GetScenario()->GetName();
			const ibScenarioInfo standing = ibScenarioInfo::Read(taken.m_strName);   // …in place of the one of its name
			taken.m_strScenarioGuid = standing.IsOk() ? standing.m_strScenarioGuid : ibString(ibGuid(ibGuid::newGuid()).str());
			RefuseOpen(taken);
			opened->SaveToBuffer(taken.m_data);
			ibScenarioInfo::Save(taken);
		};
	case ibCommand::Save: {
		ibTempFile written;
		if (!id.isValid() || !written.Open(file, ibTempFile::write) || !written.Write(info.m_data.GetData(), info.m_data.GetDataLen())) {
			refusal = ibProtocol::ibRefusal::Failed;
			error = ibT("the scenario was not written");
			return nullptr;
		}
		return []() {};   // done in the asking
	}
	case ibCommand::Remove:
		return [id]() {
			// …its tab closed first, what was not saved in it let go.
			if (ibMetaDataDocument* const open = ibScenarioEditDocument::Find(id.str())) {
				open->Modify(false);
				if (ibDocChildFrameAnyBase* const window = open->GetDocumentWindow())
					window->Close();
			}
			ibScenarioInfo::Delete(id);
		};
	case ibCommand::Start:
		break;
	default:
		refusal = ibProtocol::ibRefusal::NotFound;
		error = ibString::Format(ibT("scenarios take no command %d"), command);
		return nullptr;
	}

	std::vector<ibScenarioInfo> scenarios;
	std::vector<ibScenarioPerson> people;
	try {
		if (const ibString own = FileOf(args); !own.IsEmpty())
			scenarios.push_back(ReadFile(own));
		else if (const auto asked = args.FindChild(ibProtocol::ibSchema::ibScenarios::Scenarios))
			for (const ibDataNode& one : asked->Children()) {
				const ibString sent = one.GetValue<ibString>(ibProtocol::ibSchema::ibScenarios::File);
				scenarios.push_back(!sent.IsEmpty() ? ReadFile(sent)
					: ibScenarioInfo::Read(ibGuid(one.GetValue<ibString>(ibProtocol::ibSchema::ibScenarios::Id))));
			}
		if (scenarios.empty() || std::any_of(scenarios.begin(), scenarios.end(), [&](const ibScenarioInfo& one) { return one.m_data.GetDataLen() == 0; }))
			ibBackendException::Error(ibT("no such scenario"));
		if (const auto asked = args.FindChild(ibProtocol::ibSchema::ibScenarios::Runners))
			for (const ibDataNode& one : asked->Children()) {
				const ibString named = one.GetValue<ibString>(ibProtocol::ibSchema::ibScenarios::User);
				if (named.IsEmpty()) {
					people.push_back(ibScenarioPerson::FromRoles(one.GetValue<ibString>(ibProtocol::ibSchema::ibScenarios::Roles)));
					continue;
				}
				const ibUserInfo user = ibUserInfo::Read(ibGuid(named));
				if (!user.IsOk())
					ibBackendException::Error(ibT("no such user"));
				people.push_back(ibScenarioPerson::FromUser(user));
			}
	}
	catch (const ibCoreException& thrown) {
		refusal = ibProtocol::ibRefusal::NotFound;
		error = thrown.GetErrorDescription();
		return nullptr;
	}
	if (people.empty())
		people.push_back(ibScenarioPerson::FromRoles());

	const int atOnce = args.GetValue<std::int32_t>(ibProtocol::ibSchema::ibScenarios::AtOnce);
	const int repeat = args.GetValue<std::int32_t>(ibProtocol::ibSchema::ibScenarios::Repeat);
	return [scenarios, people, atOnce, repeat]() {
		const std::shared_ptr<ibScenarioRuns> runs = ibScenarioRuns::Current();
		if (!runs->Prepare(scenarios, people, atOnce, repeat))
			ibBackendException::Error(_("The scenarios are run already - stop them first"));
		runs->Start();
	};
}
