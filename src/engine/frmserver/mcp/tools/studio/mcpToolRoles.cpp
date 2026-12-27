////////////////////////////////////////////////////////////////////////////
//	Description : what a role actually permits
////////////////////////////////////////////////////////////////////////////
//
// THE QUESTION THIS EXISTS FOR: "why can this person not see that?" Knowing WHO
// they are is half of it - user_list answers that, with the roles they hold -
// and the other half is what those roles let through.
//
// THE RIGHT IS ASKED OF THE OBJECT, NOT OF THE ROLE. That is the shape the role
// editor is built on and it is the right way round: an object declares the
// rights that are meaningful for it - a catalog has Read and Insert, a section
// has visibility - and a role is only a column in that table. So there is no
// list of "everything a role permits" to fetch; there is a walk over the objects
// that have rights, asking each one about this role.
//
// AN OBJECT WITH NO RIGHTS IS SKIPPED, exactly as the editor skips it: it has
// nothing to grant or deny, and listing it would pad the answer with objects the
// question can never be about.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"

#include "backend/compiler/scriptCheck.h"        // ibCheckScript — a composed restriction is compiled
#include "backend/compiler/scriptComplete.h"     // ibOutlineScriptQueries — …and taken apart
#include "core/compiler/translateCode.h"      // ibTranslateCode::GetKeyWord — the parser spells its words
#include "backend/metaCollection/metaIntrospect.h"
#include "backend/metaCollection/metaSectionObject.h"
#include "backend/metadataApplication.h"
#include "backend/roleHelper.h"

#include <functional>

namespace {

using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgDifferingOnly()
{
	static const ibArg s_a(ibT("differingOnly"), ibArg::Kind::Flag,
		ibMcpText("Report only rights the named roles DISAGREE about - one grants, another refuses. "
		  "With several roles this is the comparison itself, and it is usually short."));
	return s_a;
}

const ibArg& ArgRole()
{
	static const ibArg s_a(ibT("role"), ibArg::Kind::Text,
		ibMcpText("One role's name, as it is called in the application."));
	return s_a;
}

const ibArg& ArgRoles()
{
	static const ibArg s_a(ibT("roles"), ibArg::Kind::Many,
		ibMcpText("Several role names, to compare them side by side. Omit both this and `role` to "
			  "take every role there is - which is how you ask who can reach something."));
	return s_a;
}

const ibArg& ArgObject()
{
	static const ibArg s_a(ibT("object"), ibArg::Kind::Text,
		ibMcpText("One object by name - a catalog, a document, a section, or the application by its own "
			  "name: the administration rights live on it. Objects of different kinds under one name "
			  "are all meant. Omit for all of them."));
	return s_a;
}

const ibArg& ArgDeniedOnly()
{
	static const ibArg s_a(ibT("deniedOnly"), ibArg::Kind::Flag,
		ibMcpText("Report only rights that SOMEBODY is refused. Usually the shorter half, and the "
			  "half a complaint is about."));
	return s_a;
}

const ibArg& ArgValue()
{
	static const ibArg s_a(ibT("value"), ibArg::Kind::Flag,
		ibMcpText("true grants, false denies. REQUIRED - there is no safe default for a rights "
			  "change."), /*required*/ true);
	return s_a;
}

const ibArg& ArgRights()
{
	static const ibArg s_a(ibT("rights"), ibArg::Kind::Many,
		ibMcpText("Which rights, by the names metadata_rights reports (Read, Write, Delete, Use, "
			  "Administration...). Omit for all of them. A name an object does not declare is "
			  "simply not set on it - objects declare different rights."));
	return s_a;
}

} // namespace

//---------------------------------------------------------------------------
// role_rights
//---------------------------------------------------------------------------
class ibMcpToolRoleRights : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("role_rights"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		const ibString role = ArgRole().Text(params);

		return role.IsEmpty()
			? ibMcpText("checking who has access to what")
			: ibString::Format(ibMcpText("checking what the role '%s' permits"), role);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("WHO HAS ACCESS, right by right. Every right an object declares is answered with "
			"the roles that grant it and the roles that refuse it, so comparing roles IS the "
			"answer rather than something to work out from two separate readings. Name one role "
			"to ask about that one, several to compare them, or none to ask about every role in "
			"the application. Ask it when somebody cannot see or change something: user_list "
			"says which roles they hold, and this says what those roles let through.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgRole(), ArgRoles(), ArgObject(), ArgDeniedOnly(), ArgDifferingOnly() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		// ⭐ THE ROLES BEING COMPARED, RESOLVED ONCE. One name, several names, or none at all —
		// and "none" means every role there is, because "who can reach this" is the same question
		// asked of everybody rather than a different question needing a different tool.
		//
		// Each is carried as the pair it is used as: the NAME, which is what an answer says, and
		// the ibRoleUserInfo, which is what the rights fold takes. Building the second from the
		// first inside the walk would rebuild it once per object per right.
		struct Asked {
			ibString              name;
			ibRoleCompositionMode mode;
			ibRoleUserInfo        as;
		};

		std::vector<Asked> asked;

		// 🛑 A ROLE CARRIES ITS OWN COMPOSITION, AND THE SHORT CTOR DOES NOT ASK IT.
		// ibRoleUserInfo(id) stamps Union, so a RESTRICTING role read through it would be folded
		// as a permitting one — and a restricting role grants nothing by construction (it only
		// subtracts, roleHelper.h). That reads as "this role allows everything", which is the
		// exact opposite of what it is for. The entry is built by hand so the mode comes off the
		// role itself.
		const auto describeRole = [](ibValueMetaObject* roleObject) {

			Asked one;
			one.name = roleObject->GetName();
			one.mode = roleObject->GetRoleCompositionMode();
			one.as.m_arrayRole.emplace_back(roleObject->GetAppMetaId(), one.mode);

			return one;
		};

		const auto addRole = [&](const ibString& name) -> bool {

			ibValueMetaObject* roleObject =
				ibFindMetaObject(activeMetaData, ibT("Role"), name);

			if (roleObject == nullptr) {
				refusal = ibString::Format(
					ibMcpText("This application has no role named '%s'."), name);
				return false;
			}

			asked.push_back(describeRole(roleObject));
			return true;
		};

		const ibString roleName = ArgRole().Text(params);

		if (!roleName.IsEmpty() && !addRole(roleName))
			return false;

		if (auto several = params.FindField(ArgRoles().Name()))
			if (several->Kind() == ibDataKind::Array)
				for (const ibDataValue& one : several->AsArray())
					if (one.Kind() == ibDataKind::String && !addRole(one.AsString()))
						return false;

		if (asked.empty())
			for (ibValueMetaObject* object :
				activeMetaData->GetAnyArrayObject(g_metaRoleCLSID))
				if (object != nullptr && !object->IsDeleted())
					asked.push_back(describeRole(object));

		if (asked.empty()) {
			refusal = ibMcpText("This application declares no roles, so nothing is governed by them - "
				"everything falls back to each right's own default. metadata_rights says what "
				"those defaults are.");
			return false;
		}

		const ibString only = ArgObject().Text(params);
		const bool deniedOnly = ArgDeniedOnly().Flag(params);
		const bool differingOnly = ArgDifferingOnly().Flag(params);

		std::vector<ibDataValue> objects;

		// A SECTION NESTS, and a sub-section bears rights of its own. Walking only
		// the top level would report a section as permitted while everything inside
		// it stayed shut — which is exactly the complaint this tool answers, given
		// the wrong answer. The editor recurses; so does this.
		std::function<void(ibValueMetaObject*, const ibString&)> consider =
			[&](ibValueMetaObject* object, const ibString& path) {

			if (object == nullptr || object->IsDeleted())
				return;

			const ibString here = path.IsEmpty()
				? object->GetName()
				: path + ibT(".") + object->GetName();

			// No rights declared, nothing any role could be asked about. A section
			// with none still has children that may have some.
			if (object->GetRoleCount() > 0
				&& (only.IsEmpty()
					|| stringUtils::IsSameAs(only, object->GetName())
					|| stringUtils::IsSameAs(only, here))) {

				std::vector<ibDataValue> rights;
				bool anyDenied = false;
				bool anyDiffering = false;

				for (unsigned int index = 0; index < object->GetRoleCount(); ++index) {

					const ibRole* right = object->GetRole(index);
					if (right == nullptr)
						continue;

					// ⭐ THE RIGHT IS THE ROW, THE ROLES ARE THE ANSWER. Asked this way round
					// because the question is "who can do this" — a shape that has to be worked
					// out from two separate readings is not an answer to it, and comparing roles
					// by eye across lists is exactly where a wrong conclusion comes from.
					std::vector<ibDataValue> grantedBy;
					std::vector<ibDataValue> deniedBy;

					for (const Asked& who : asked) {
						if (object->AccessRight(right, who.as))
							grantedBy.push_back(ibDataValue::String(who.name));
						else
							deniedBy.push_back(ibDataValue::String(who.name));
					}

					// THEY DISAGREE HERE — the whole point of naming more than one, said as a
					// fact rather than left to be inferred from two array lengths.
					const bool differs = !grantedBy.empty() && !deniedBy.empty();

					anyDenied = anyDenied || !deniedBy.empty();
					anyDiffering = anyDiffering || differs;

					if (deniedOnly && deniedBy.empty())
						continue;
					if (differingOnly && !differs)
						continue;

					std::shared_ptr<ibDataNode> row = std::make_shared<ibDataNode>();
					row->SetValue(ibT("right"), right->GetName());
					row->AddField(ibT("grantedBy"), ibDataValue::Array(grantedBy));
					row->AddField(ibT("deniedBy"), ibDataValue::Array(deniedBy));

					if (differs)
						row->AddField(ibT("differs"), ibDataValue::Bool(true));

					// ⚠ WHETHER ANYBODY ACTUALLY SET THIS is deliberately NOT answered here:
					// ibAccessObject keeps the map private and only folds it, so the question
					// cannot be asked without widening a header the whole tree includes.
					// metadata_rights carries the default instead, which is the same fact from
					// the side that owns it — a right nobody flipped answers with `whenUnset`.
					rights.push_back(ibDataValue::Child(row));
				}

				const bool worthReporting = !rights.empty()
					&& (!deniedOnly || anyDenied)
					&& (!differingOnly || anyDiffering);

				if (worthReporting) {

					std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
					entry->SetValue(ibT("object"), here);
					entry->SetValue(ibT("kind"), object->GetClassName());
					entry->SetValue(ibT("id"), object->GetAppMetaId());

					if (anyDiffering)
						entry->AddField(ibT("differs"), ibDataValue::Bool(true));

					entry->AddField(ibT("rights"), ibDataValue::Array(rights));

					objects.push_back(ibDataValue::Child(entry));
				}
			}

			// ⭐ THE CLSID IS THE ANSWER. It was asked first and then asked again as a cast, which
			// cannot say anything the first test did not: an exact class id is an exact type. Two
			// spellings of one question, and the second one carries a null branch that is dead.
			if (object->GetClassType() != g_metaSectionCLSID)
				return;

			ibValueMetaObjectSection* section = static_cast<ibValueMetaObjectSection*>(object);

			for (ibValueMetaObjectSection* child : section->GetInterfaceArrayObject())
				consider(child, here);
		};

		// ⭐ THE ROOT COUNTS, AND IT IS NOT IN THE ARRAY. Administration, Update database
		// application, Active users and Single-user mode are declared on the APPLICATION object,
		// so a walk over the metaobject array alone answers "this role denies nothing" about
		// precisely the rights an access question is usually about.
		consider(activeMetaData->GetRootMetaObject(), ibEmptyString);

		for (ibValueMetaObject* object : activeMetaData->GetAnyArrayObject())
			consider(object, ibEmptyString);

		// ⭐ WHO WAS ASKED, AND WHAT KIND OF ROLE EACH IS — the classification, not just the name.
		// The two modes are not two flavours of the same thing: a PERMITTING role adds (any one
		// granting is enough) and a RESTRICTING role only subtracts, granting nothing on its own.
		// So the same word in `grantedBy` means "allows" for one and "does not object" for the
		// other, and a reader given only the names would draw the wrong conclusion from the right
		// data.
		std::vector<ibDataValue> who;
		bool anyRestricting = false;

		for (const Asked& one : asked) {

			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("role"), one.name);
			// ⚠ wxString, not the ternary's `const wchar_t*` — ibDataCodec has no specialisation
			// for a raw pointer, and the failure is a template error inside dataBuilder.h rather
			// than anything pointing here.
			entry->SetValue(ibT("mode"), ibString(one.mode == ibRoleCompositionMode_Intersection
				? ibT("restricting") : ibT("permitting")));

			who.push_back(ibDataValue::Child(entry));

			anyRestricting = anyRestricting
				|| one.mode == ibRoleCompositionMode_Intersection;
		}

		result.AddField(ibT("roles"), ibDataValue::Array(who));
		result.AddField(ibT("count"), ibDataValue::Int((std::int64_t)objects.size()));
		result.AddField(ibT("objects"), ibDataValue::Array(objects));

		if (anyRestricting)
			result.SetValue(ibT("composition"),
				ibMcpText("A restricting role grants nothing of its own - it SUBTRACTS from whatever the "
				  "permitting roles allowed, and no further role can widen past it. Read it in "
				  "`grantedBy` as 'does not object', never as 'allows'. The verdict a user "
				  "actually gets is (any permitting role grants) AND (every restricting role "
				  "agrees), so the order roles are assigned in never changes it."));

		if (objects.empty())
			result.SetValue(ibT("note"), only.IsEmpty()
				? ibMcpText("Nothing to report - either no object declares rights, or nothing matched the "
					"filters.")
				: ibMcpText("That object declares no rights, or does not exist under that name."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolRoleRights);

//---------------------------------------------------------------------------
// metadata_rights
//---------------------------------------------------------------------------
//
// ⭐ WHAT AN OBJECT DECLARES, ASKED OF THE OBJECT. role_rights answers "what does this ROLE let
// through", which presupposes knowing the names to look for; this is the other question, and the
// one that comes first: a catalog declares Read / Write / Delete, a section declares Use, the
// application root declares Administration and Update database. Nothing shares a
// list — every metatype states its own where it is built (CreateRole in the metaobject's header),
// so the only honest answer is to ask each object.
//
// ⭐ AND IT REPORTS THE DEFAULT. A right nobody ever flipped is not denied: it falls back to the
// value declared with it (roleHelper.cpp). That is why a brand-new role appears to permit things
// nobody granted, and it cannot be understood from the checkbox alone — so the default is part of
// the answer rather than a footnote.
//
//---------------------------------------------------------------------------

class ibMcpToolMetadataRights : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("metadata_rights"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		const ibString object = ArgObject().Text(params);

		return object.IsEmpty()
			? ibMcpText("reading which rights the application declares")
			: ibString::Format(ibMcpText("reading which rights '%s' declares"), object);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Which rights a metaobject declares, and what each one answers when no role ever "
			"set it. Ask this BEFORE role_grant: every metatype declares its own rights (a catalog "
			"has Read, Write, Delete; a section has Use; the application root has Administration "
			"and Update database) and there is no shared list. Without `object` it "
			"answers for the whole application, grouped by the set of rights declared.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {  };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		const ibString only = ArgObject().Text(params);

		std::vector<ibDataValue> objects;
		bool foundNamed = false;

		std::function<void(ibValueMetaObject*, const ibString&)> describe =
			[&](ibValueMetaObject* object, const ibString& path) {

			if (object == nullptr || object->IsDeleted())
				return;

			const ibString here = path.IsEmpty()
				? object->GetName()
				: path + ibT(".") + object->GetName();

			const bool thisOne = only.IsEmpty()
				|| stringUtils::IsSameAs(only, object->GetName())
				|| stringUtils::IsSameAs(only, here);

			if (thisOne) {

				foundNamed = true;

				if (object->GetRoleCount() > 0) {

					std::vector<ibDataValue> rights;

					for (unsigned int index = 0; index < object->GetRoleCount(); ++index) {

						const ibRole* right = object->GetRole(index);
						if (right == nullptr)
							continue;

						std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
						entry->SetValue(ibT("name"), right->GetName());
						entry->SetValue(ibT("label"), right->GetLabel());
						entry->AddField(ibT("whenUnset"), ibDataValue::Bool(right->GetDefValue()));

						rights.push_back(ibDataValue::Child(entry));
					}

					std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
					entry->SetValue(ibT("object"), here);
					entry->SetValue(ibT("kind"), object->GetClassName());
					entry->SetValue(ibT("id"), object->GetAppMetaId());

					// ROW OR TABLE — the object's own answer, and it changes what a right MEANS:
					// a register controls its whole table, a catalog element controls itself.
					entry->AddField(ibT("perRecord"), ibDataValue::Bool(object->IsAccessPerRecord()));
					entry->AddField(ibT("rights"), ibDataValue::Array(rights));

					objects.push_back(ibDataValue::Child(entry));
				}
			}

			// ⭐ THE CLSID IS THE ANSWER. It was asked first and then asked again as a cast, which
			// cannot say anything the first test did not: an exact class id is an exact type. Two
			// spellings of one question, and the second one carries a null branch that is dead.
			if (object->GetClassType() != g_metaSectionCLSID)
				return;

			ibValueMetaObjectSection* section = static_cast<ibValueMetaObjectSection*>(object);

			for (ibValueMetaObjectSection* child : section->GetInterfaceArrayObject())
				describe(child, here);
		};

		// The root first, and it is NOT in the array — see the note on role_grant. The rights that
		// decide whether anybody may administer anything live only here.
		describe(activeMetaData->GetRootMetaObject(), ibEmptyString);

		for (ibValueMetaObject* object : activeMetaData->GetAnyArrayObject())
			describe(object, ibEmptyString);

		if (!only.IsEmpty() && !foundNamed) {
			refusal = ibString::Format(
				ibMcpText("This application has no object named '%s'."), only);
			return false;
		}

		result.AddField(ibT("count"), ibDataValue::Int((std::int64_t)objects.size()));
		result.AddField(ibT("objects"), ibDataValue::Array(objects));

		if (objects.empty())
			result.SetValue(ibT("note"),
				ibMcpText("That object declares no rights - nothing about it is governed by roles."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolMetadataRights);

//---------------------------------------------------------------------------
// role_grant
//---------------------------------------------------------------------------
//
// ⭐ THE WRITING END OF THE SAME TABLE. role_rights reads the column; this sets it. The walk is
// deliberately identical - same recursion, same "an object with no rights is skipped" - because a
// caller that read an answer and acts on it must be addressing the same objects it was shown.
//
// ⭐ WHY "EVERYTHING" IS THE FIRST THING A ROLE NEEDS. Rights are not stored per role: an object
// keeps a map of what was SET, and a right nobody flipped falls back to the DEFAULT declared where
// it was created (roleHelper.cpp, ibAccessObject::AccessRight). So a freshly created role is not
// empty - it is SILENT, and silence reads as the default. That is fine until the application
// wants a real administrator: a role has to say so out loud, on every object, before a narrower
// role beside it means anything. Granting object by object is a thousand calls; this is one, and
// it is what the first role in an application is for.
//
// ⚠ IT WRITES, AND SAYS HOW MUCH. Changed objects are COUNTED, not listed - an application-wide
// grant would answer with the whole tree and drown the number that matters.
//
//---------------------------------------------------------------------------

class ibMcpToolRoleGrant : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("role_grant"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		const ibString role = ArgRole().Text(params);
		const ibString object = ArgObject().Text(params);

		if (object.IsEmpty())
			return ArgValue().Flag(params)
				? ibString::Format(ibMcpText("granting '%s' everything"), role)
				: ibString::Format(ibMcpText("denying '%s' everything"), role);

		return ibString::Format(ibMcpText("setting what '%s' may do with '%s'"), role, object);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Grant or deny rights to a role - the checkboxes in the role editor. Without "
			"`object` it applies to EVERY object that declares rights, which is how an "
			"administrator role is made: grant it everything once, then create narrower roles "
			"beside it. Without `rights` it applies to every right the object declares. A new role "
			"grants nothing explicitly and merely falls back to each right's default, so say what "
			"it may do before relying on it. metadata_rights lists the names.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgRole(), ArgValue(), ArgObject(), ArgRights() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		const ibString roleName = ArgRole().Text(params);
		ibValueMetaObject* roleObject = ibFindMetaObject(activeMetaData, ibT("Role"), roleName);

		if (roleObject == nullptr) {
			refusal = ibString::Format(ibMcpText("This application has no role named '%s'."), roleName);
			return false;
		}

		// ⚠ NO DEFAULT for the value: a rights change assumed in either direction is a security
		// decision nobody made.
		auto asked = params.FindField(ArgValue().Name());

		if (!asked || asked->Kind() != ibDataKind::Bool) {
			refusal = ibMcpText("Say value: true to grant or value: false to deny. Nothing was changed.");
			return false;
		}

		const bool value = asked->AsBool();
		const ibRoleId roleId = roleObject->GetAppMetaId();

		const ibString only = ArgObject().Text(params);

		// WHICH RIGHTS, held as words. Empty means "whatever this object declares", decided per
		// object rather than once, because objects declare different ones.
		std::vector<ibString> wantedRights;

		if (auto named = params.FindField(ArgRights().Name()))
			if (named->Kind() == ibDataKind::Array)
				for (const ibDataValue& one : named->AsArray())
					if (one.Kind() == ibDataKind::String)
						wantedRights.push_back(one.AsString());

		int touchedObjects = 0;
		int touchedRights = 0;
		bool foundNamed = false;
		ibString declared;   // the rights of the object named, for the refusal of others

		std::function<void(ibValueMetaObject*, const ibString&)> apply =
			[&](ibValueMetaObject* object, const ibString& path) {

			if (object == nullptr || object->IsDeleted())
				return;

			const ibString here = path.IsEmpty()
				? object->GetName()
				: path + ibT(".") + object->GetName();

			const bool thisOne = only.IsEmpty()
				|| stringUtils::IsSameAs(only, object->GetName())
				|| stringUtils::IsSameAs(only, here);

			if (thisOne) {

				foundNamed = true;
				int settled = 0;

				for (unsigned int index = 0; index < object->GetRoleCount(); ++index) {

					const ibRole* right = object->GetRole(index);
					if (right == nullptr)
						continue;
					if (!only.IsEmpty())
						declared << (declared.IsEmpty() ? ibT("") : ibT(", ")) << right->GetName();

					if (!wantedRights.empty()) {

						bool named = false;

						for (const ibString& wanted : wantedRights)
							if (stringUtils::IsSameAs(wanted, right->GetName())) {
								named = true;
								break;
							}

						if (!named)
							continue;
					}

					if (object->SetRight(right, roleId, value))
						settled++;
				}

				if (settled > 0) {
					touchedObjects++;
					touchedRights += settled;
				}
			}

			// ⭐ THE CLSID IS THE ANSWER. It was asked first and then asked again as a cast, which
			// cannot say anything the first test did not: an exact class id is an exact type. Two
			// spellings of one question, and the second one carries a null branch that is dead.
			if (object->GetClassType() != g_metaSectionCLSID)
				return;

			ibValueMetaObjectSection* section = static_cast<ibValueMetaObjectSection*>(object);

			for (ibValueMetaObjectSection* child : section->GetInterfaceArrayObject())
				apply(child, here);
		};

		// ⭐ THE ROOT COUNTS, AND IT IS NOT IN THE ARRAY. Administration, Update database
		// application, Active users and Single-user mode are declared on the APPLICATION object
		// - precisely the rights an administrator role exists to hold. A walk over the metaobject
		// array alone would report success and grant none of them.
		apply(activeMetaData->GetRootMetaObject(), ibEmptyString);

		for (ibValueMetaObject* object : activeMetaData->GetAnyArrayObject())
			apply(object, ibEmptyString);

		if (!only.IsEmpty() && !foundNamed) {
			refusal = ibString::Format(
				ibMcpText("This application has no object named '%s'."), only);
			return false;
		}
		if (!only.IsEmpty() && touchedRights == 0) {
			refusal = declared.IsEmpty()
				? ibString::Format(ibMcpText("'%s' declares no rights. Nothing was changed."), only)
				: ibString::Format(ibMcpText("'%s' declares no right of those names; its rights: %s. Nothing was changed."), only, declared);
			return false;
		}

		if (touchedRights > 0)
			activeMetaData->Modify(true);

		result.SetValue(ibT("role"), roleObject->GetName());
		result.AddField(ibT("value"), ibDataValue::Bool(value));
		result.AddField(ibT("objects"), ibDataValue::Int((std::int64_t)touchedObjects));
		result.AddField(ibT("rights"), ibDataValue::Int((std::int64_t)touchedRights));

		if (touchedRights == 0)
			result.SetValue(ibT("note"),
				ibMcpText("Nothing declares rights under those names - check them against metadata_rights."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolRoleGrant);

//---------------------------------------------------------------------------
// role_restrict — writing the row filter, in the shape this platform expects
//---------------------------------------------------------------------------
//
// WHY A VERB OF ITS OWN. A restriction is not a query somebody runs; it is a HANDLER on a role that
// folds a filter into a query somebody ELSE is running — and almost everything that goes wrong with
// one goes wrong before any SQL: the wrong handler name, a missing `Allowed = True` (which fails
// CLOSED and reads to a user as "the data vanished"), the other dialect's block syntax, an alias
// that is not bound. None of that is visible in a text editor and all of it is answerable here.
//
// So this composes the whole handler out of the clauses, compiles it in THIS application's
// context, and hands back the text with what the compiler made of it. Installing it is a separate
// act (module_write): composing and installing are different amounts of consent.
//
//---------------------------------------------------------------------------

namespace {

const ibArg& ArgWhere()
{
	static const ibArg s_a(ibT("where"), ibArg::Kind::Text,
		ibMcpText("The condition rows must hold, written over the aliases - `s.Company = "
		  "SessionParameters.Company`. Omit it only when the joins alone are the restriction "
		  "(an inner join drops what it does not match)."));
	return s_a;
}

const ibArg& ArgJoins()
{
	static const ibArg s_a(ibT("joins"), ibArg::Kind::Many,
		ibMcpText("Tables to bring in, each written as the clause tail exactly as the language takes "
		  "it: `a in Data.From(InformationRegisters.UserWarehouses) on s.Warehouse = a.Warehouse`. "
		  "The word `join` is added for you; everything after it is yours. May be repeated."));
	return s_a;
}

const ibArg& ArgAlias()
{
	static const ibArg s_a(ibT("alias"), ibArg::Kind::Text,
		ibMcpText("The name bound to one row of the query being narrowed. Defaults to `s`."));
	return s_a;
}

const ibArg& ArgOperation()
{
	static const ibArg s_a(ibT("operation"), ibArg::Kind::Text,
		ibMcpText("Which handler this is for - `read` narrows what a role SEES (OnAccessRead), "
		  "`write` what it may change (OnAccessWrite). Defaults to read."),
		/*required*/ false, { ibT("read"), ibT("write") });
	return s_a;
}

} // namespace

class ibMcpToolRoleRestrict : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("role_restrict"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("writing a row restriction");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("WRITE A ROW-LEVEL RESTRICTION IN THE SHAPE THIS PLATFORM EXPECTS. Give it the "
			"clauses - a condition, and the tables to join - and it composes the whole handler, "
			"compiles it against this application, and answers with the text plus what the COMPILER "
			"made of it: which names are bound, and any refusal.\n\n"
			"WHAT A RESTRICTION IS HERE: not an SQL template woven into queries, but a PROCEDURE on a "
			"Role - `OnAccessRead(Source, Operation, Allowed)` - that folds a filter into `Source` and "
			"then sets `Allowed = True`. It is a real module, so the debugger steps into it, and the "
			"query door runs it on every read, so nothing bypasses it.\n\n"
			"THE TRAP IT EXISTS TO CLOSE: the handler FAILS CLOSED. Not setting `Allowed = True` - "
			"falling through, swallowing an exception - DENIES the query, and a denial reads to a user "
			"as 'the data vanished'. The composed text always sets it.\n\n"
			"The handler runs for EVERY source, and the composed one restricts each the same: a restriction "
			"meant for one source goes under its type - `if (Source.Type == Type(\"CatalogRef.X\"))` (a "
			"reference's type, or a register's record key's: `AccumulationRegisterRecordKey.X`). `Source` "
			"itself compared with a name raises, and the query is denied.\n\n"
			"It composes and checks; it does not install. Write the text into the role's module with "
			"`module_write` when it says what you meant. `linq_methods` gives the clause grammar and "
			"`script_query` takes an existing restriction apart.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {
			ArgRole(), ArgWhere(), ArgJoins(), ArgAlias(), ArgOperation()
		};
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		if (activeMetaData == nullptr || !activeMetaData->IsOpen()) {
			refusal = ibMcpText("No application is open, and a restriction is written against one.");
			return false;
		}

		// ⭐ THE ROLE IS OPTIONAL AND CHECKED WHEN GIVEN. Composing needs no role at all; naming one
		// is how a caller learns, before writing anything, that it exists.
		const ibString roleName = ArgRole().Text(params);
		ibValueMetaObject* roleObject = nullptr;
		if (!roleName.IsEmpty()) {
			roleObject = ibFindMetaObject(activeMetaData, ibT("Role"), roleName);
			if (roleObject == nullptr) {
				refusal = ibString::Format(
					ibMcpText("This application has no role named '%s'."), roleName);
				return false;
			}
		}

		std::vector<ibString> joins;
		if (auto several = params.FindField(ArgJoins().Name()))
			if (several->Kind() == ibDataKind::Array)
				for (const ibDataValue& one : several->AsArray())
					if (one.Kind() == ibDataKind::String && !one.AsString().IsEmpty())
						joins.push_back(one.AsString());

		const ibString where = ArgWhere().Text(params);
		if (where.IsEmpty() && joins.empty()) {
			refusal = ibMcpText("A restriction with neither a condition nor a join restricts nothing - "
				"say which rows are to be kept.");
			return false;
		}

		ibString alias = ArgAlias().Text(params);
		if (alias.IsEmpty())
			alias = ibT("s");

		const bool forWrite = ArgOperation().Text(params).IsSameAs(ibT("write"), false);
		const ibString handler = forWrite ? ibT("OnAccessWrite") : ibT("OnAccessRead");

		// 🛑 THE KEYWORDS COME FROM THE PARSER'S OWN TABLE, and the BLOCK SYNTAX from the
		// application that will hold this. Composing a braced body for an application written in
		// words yields a text that cannot compile — and the failure would read as a mistake in the
		// restriction rather than in the wrapper around it.
		const auto word = [](int key) { return ibTranslateCode::GetKeyWord(key); };
		const bool inWords = ibApplicationWritesInWords(activeMetaData);

		ibString restriction = word(KEY_RESTRICT) + ibT(" ") + alias
			+ ibT(" ") + word(KEY_IN) + ibT(" Source");
		for (const ibString& one : joins)
			restriction += ibT("\n\t\t") + word(KEY_JOIN) + ibT(" ") + one;
		if (!where.IsEmpty())
			restriction += ibT("\n\t\t") + word(KEY_WHERE) + ibT(" ") + where;

		ibString text;
		text << ibT("Procedure ") << handler << ibT("(Source, Operation, Allowed)")
		     << (inWords ? ibT("\n") : ibT(" {\n"))
		     << ibT("\tSource = ") << restriction << ibT(";\n")   // assigned back: the narrowing is said (a bare one folds too)
		     << ibT("\tAllowed = True;\n")
		     << (inWords ? ibT("EndProcedure\n") : ibT("}\n"));

		// ⭐⭐ AND THEN IT IS COMPILED, because a composed text that does not compile is a worse
		// answer than no text: it looks finished. Two doors read the one compile — one for what it
		// refused, one for what it understood.
		const std::vector<ibDiagnostic> found = ibCheckScript(text, handler, activeMetaData);
		const std::vector<ibQueryOutline> outlines =
			ibOutlineScriptQueries(text, handler, activeMetaData);

		result.SetValue(ibT("handler"), handler);
		result.SetValue(ibT("syntax"), ibString(inWords ? ibT("words") : ibT("braces")));
		result.SetValue(ibT("restriction"), restriction);
		result.SetValue(ibT("text"), text);
		if (roleObject != nullptr) {
			result.SetValue(ibT("role"), roleObject->GetName());
			result.SetValue(ibT("roleId"), roleObject->GetAppMetaId());
		}

		// The names the restriction binds, as the compiler read them — the half that says the
		// aliases in the condition are the aliases the clauses actually declared.
		std::vector<ibDataValue> binds;
		for (const ibQueryOutline& outline : outlines)
			for (const ibQueryOutlineBinding& binding : outline.m_bindings) {
				std::shared_ptr<ibDataNode> one = std::make_shared<ibDataNode>();
				one->SetValue(ibT("name"), binding.m_name);
				one->SetValue(ibT("from"), binding.m_origin);
				binds.push_back(ibDataValue::Child(one));
			}
		result.AddField(ibT("binds"), ibDataValue::Array(binds));

		result.AddField(ibT("compiles"), ibDataValue::Bool(found.empty()));
		if (!found.empty()) {
			// The FIRST refusal, which is the one that ended the compile — the rest would be
			// consequences of it. `script_check` is the door for a full report.
			std::shared_ptr<ibDataNode> why = std::make_shared<ibDataNode>();
			why->SetValue(ibT("message"), found.front().m_message);
			why->AddField(ibT("line"), ibDataValue::Int((std::int64_t)found.front().m_line));
			if (!found.front().m_codeLine.IsEmpty())
				why->SetValue(ibT("at"), found.front().m_codeLine);
			result.AddField(ibT("refused"), ibDataValue::Child(why));
		}

		result.SetValue(ibT("next"), roleObject != nullptr
			? ibString::Format(
				ibMcpText("Write this into role '%s' with module_write when it says what you meant. "
				  "The query door runs it on every read; the debugger steps into it."),
				roleObject->GetName())
			: ibMcpText("Name a role to be told where this goes, then write it in with module_write. "
			  "The query door runs it on every read, and the debugger steps into it."));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolRoleRestrict);
