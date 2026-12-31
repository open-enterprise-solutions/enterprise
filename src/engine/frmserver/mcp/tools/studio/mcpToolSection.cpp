////////////////////////////////////////////////////////////////////////////
//	Description : what is checked into a section — the command interface
////////////////////////////////////////////////////////////////////////////
//
// ⭐ THE TICK-BOX, WHICH IS ALL A SECTION IS. A section (`Section` under Shared) declares nothing
// about its contents; the CONTENTS declare their sections. Every metaobject carries a set of
// section ids (ibInterfaceObject::m_interfaces, backend/interfaceHelper.h) and the section's editor
// simply paints one column of checkboxes over the whole tree — which is why "what is in this
// section" is a walk, and "put this in that section" is one call on the OBJECT.
//
// ⭐ THE MECHANISM WAS ALREADY THERE, AND HAD NO DOOR: SetInterface / IsSetInterface have existed
// as long as sections have. Nothing here computes membership — it asks and it sets.
//
// ⚠ AND IT IS THE LAST STEP OF BUILDING ANYTHING. A catalog nobody checked into a section exists,
// compiles, restructures and is reachable from script — and is invisible in the application,
// because the command interface is what a person navigates by. That is why this refuses quietly
// nowhere: an object outside every section is a finished object nobody can open.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"

#include "backend/metaCollection/metaIntrospect.h"
#include "backend/metaCollection/metaSectionObject.h"
#include "backend/metaCollection/metaCommandGroupObject.h"   // where on the section page an item stands
#include "core/description/typeDescription.h"   // a command's ParameterType — what it is typed FOR
#include "backend/metadataApplication.h"
#include "core/stringUtils.h"

#include <functional>
#include <map>
#include <set>

namespace {

// ⭐⭐ THE TREE FINDS ITS OWN. This was two hand-written functions — one recursing through
// GetInterfaceArrayObject, one walking every top-level section and casting each result — and both
// of them are ibMetaData::FindAnyObjectByFilter, which takes a name, a clsid filter and a flag
// saying "descend". It even settles the cast the same way: when the clsid filter matched it
// static_casts, because an exact class id IS an exact type.
//
// SECTIONS NEST, which is why the third argument is true: a caller naming a sub-section means that
// sub-section, at whatever depth. That is the whole reason the hand-rolled recursion existed.
// ⭐ BY NAME OR BY ID, because a caller holding one should not have to fetch the other. Every other
// verb here addresses a metaobject by the `id` the tree hands out, and this one asked for a NAME:
// a newcomer with the section's id in front of them met two refusals in a row before guessing that
// this door speaks a different language (measured over MCP, 2026-09-03).
//
// The id is the steadier of the two — it survives a rename — so a number is read as one; anything
// else is the name, which is what a person reads in the tree.
ibValueMetaObjectSection* FindSection(ibMetaData* metaData, const ibString& nameOrId)
{
	// The SAME finder answers both: its filter is a template, so a name and an id are two spellings
	// of one question rather than two searches. The class filter stands either way, so a number that
	// happens to be some other object's id finds nothing here instead of finding the wrong thing.
	long long asId = 0;   // the application's metaId (core/appMetaId.h), as the text writes it
	if (nameOrId.ToLongLong(&asId) && asId > 0)
		return metaData->FindAnyObjectByFilter<ibValueMetaObjectSection>(
			asId, g_metaSectionCLSID, /*use_child_filter*/ true);

	return metaData->FindAnyObjectByFilter<ibValueMetaObjectSection>(
		nameOrId, g_metaSectionCLSID, /*use_child_filter*/ true);
}

// Every section in the tree, deepest last — for saying which ones exist when a name misses. A
// refusal that lists the alternatives ends the guessing in one round trip.
void CollectSectionNames(ibValueMetaObjectSection* where, const ibString& path,
	std::vector<ibString>& into)
{
	if (where == nullptr || where->IsDeleted())
		return;

	const ibString here = path.IsEmpty()
		? where->GetName() : path + ibT(".") + where->GetName();

	into.push_back(here);

	for (ibValueMetaObjectSection* child : where->GetInterfaceArrayObject())
		CollectSectionNames(child, here, into);
}

std::vector<ibString> AllSectionNames(ibMetaData* metaData)
{
	std::vector<ibString> names;

	for (ibValueMetaObjectSection* object : metaData->GetAnyArrayObject<ibValueMetaObjectSection>(g_metaSectionCLSID))
		CollectSectionNames(object, ibEmptyString, names);

	return names;
}

// The ids of every section, at every depth — so "does this object belong anywhere" is one set
// lookup instead of a walk per object.
void CollectSectionIds(ibValueMetaObjectSection* where, std::set<ibAppMetaId>& into)
{
	if (where == nullptr || where->IsDeleted())
		return;

	into.insert(where->GetAppMetaId());

	for (ibValueMetaObjectSection* child : where->GetInterfaceArrayObject())
		CollectSectionIds(child, into);
}

ibString ListNames(const std::vector<ibString>& names)
{
	ibString out;

	for (const ibString& name : names) {
		if (!out.IsEmpty())
			out += ibT(", ");
		out += name;
	}

	return out;
}

// An id argument, read only when it really is a number — AsInt raises on anything else, and a
// caller passing a name where an id belongs deserves a sentence rather than an exception.
bool ReadId(const ibDataValue& value, ibAppMetaId& id)
{
	if (value.Kind() != ibDataKind::Number)
		return false;

	id = value.AsInt();
	return true;
}

using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgSection()
{
	static const ibArg s_a(ibT("section"), ibArg::Kind::Text,
		ibMcpText("The section - its name, or the id the tree gives it. Sections nest: name the "
			  "sub-section itself, not the path to it."), /*required*/ true);
	return s_a;
}

const ibArg& ArgId()
{
	static const ibArg s_a(ibT("id"), ibArg::Kind::Whole,
		ibMcpText("The metaobject to check in, by id from metadata_list or metadata_create."));
	return s_a;
}

const ibArg& ArgIds()
{
	static const ibArg s_a(ibT("ids"), ibArg::Kind::Many,
		ibMcpText("Several at once, instead of `id`. Each is reported on separately, and one bad id "
			  "does not undo the rest."));
	return s_a;
}

const ibArg& ArgRemove()
{
	static const ibArg s_a(ibT("remove"), ibArg::Kind::Flag,
		ibMcpText("Take them OUT of the section instead of putting them in. Off by default."));
	return s_a;
}

} // namespace

//---------------------------------------------------------------------------
// section_include
//---------------------------------------------------------------------------

class ibMcpToolSectionInclude : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("section_include"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		// 🛑 IT READ `id` AND THE CALL HAD PASSED `ids`, so the line came out as "putting '' into
		// the section 'Warehouse'" — empty quotes where the substance should be. A person watching
		// the window saw something happen to nothing.
		//
		// ⭐ AND ONE NAME WOULD NOT HAVE BEEN ENOUGH EITHER. This tool takes a batch, and "putting
		// 'Goods' into..." while five others go in beside it is a line that is true and still
		// misleading. What a watcher needs is HOW MANY, and the names while they still fit.
		ibString what;

		if (auto many = params.FindField(ArgIds().Name())) {
			if (many->Kind() == ibDataKind::Array) {

				const size_t count = many->AsArray().size();

				what = count == 1
					? ibMcpNameOf(params, ArgIds().Name())
					: ibString::Format(ibMcpText("%u objects"), (unsigned)count);
			}
		}
		else if (params.Has(ArgId().Name())) {
			what = ibMcpNameOf(params);
		}

		if (what.IsEmpty())
			what = ibT("nothing");

		return ArgRemove().Flag(params)
			? ibString::Format(ibMcpText("taking %s out of the section '%s'"),
				what, ArgSection().Text(params))
			: ibString::Format(ibMcpText("putting %s into the section '%s'"),
				what, ArgSection().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Check a metaobject into a section, or take it out - the tick-boxes the section's "
			"editor shows. THIS IS THE LAST STEP OF BUILDING ANYTHING a person is meant to open: a "
			"catalog or a document outside every section works perfectly and is invisible in the "
			"running application, because sections ARE the command interface. Takes several ids at "
			"once, since a section is normally filled in one go.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgSection(), ArgId(), ArgIds(), ArgRemove() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaDataApplicationBase* metaData = activeMetaData;

		if (metaData == nullptr || !metaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		const ibString sectionName = ArgSection().Text(params);

		ibValueMetaObjectSection* section = FindSection(metaData, sectionName);

		if (section == nullptr) {
			const std::vector<ibString> known = AllSectionNames(metaData);

			// ⭐ REFUSED WITH THE ANSWER. A caller that misspelled a section can act on this reply;
			// one told only "not found" has to go and ask a second question.
			refusal = known.empty()
				? ibMcpText("This application declares no sections at all. Create one under "
					"Common - Sections first (metadata_create kind=Section).")
				: ibString::Format(ibMcpText("No section is called '%s'. There is: %s."),
					sectionName, ListNames(known));
			return false;
		}

		const bool remove = ArgRemove().Flag(params);

		// ONE ID OR MANY, read into one list so the loop below is the only place that knows how.
		std::vector<ibAppMetaId> wanted;

		if (auto many = params.FindField(ArgIds().Name())) {
			if (many->Kind() == ibDataKind::Array)
				for (const ibDataValue& one : many->AsArray()) {
					ibAppMetaId id;
					if (ReadId(one, id))
						wanted.push_back(id);
				}
		}

		if (auto one = params.FindField(ArgId().Name())) {
			ibAppMetaId id;
			if (ReadId(*one, id))
				wanted.push_back(id);
		}

		if (wanted.empty()) {
			refusal = ibMcpText("Nothing to check in - pass `id`, or `ids` for several.");
			return false;
		}

		std::vector<ibDataValue> done;
		std::vector<ibDataValue> failed;
		bool changed = false, documentCame = false;

		for (const ibAppMetaId& id : wanted) {

			ibValueMetaObject* object = ibFindMetaObjectById(metaData, id);

			if (object == nullptr || object->IsDeleted()) {
				failed.push_back(ibDataValue::String(
					ibString::Format(ibMcpText("#%lld - no such object"), static_cast<long long>(id))));
				continue;
			}

			// ⚠ A SECTION CANNOT HOLD ITSELF. It would read as a cycle to every walk over the
			// interface, and the editor does not offer the box either.
			if (object == section) {
				failed.push_back(ibDataValue::String(
					ibString::Format(ibMcpText("%s - a section cannot contain itself"), object->GetName())));
				continue;
			}

			// ⭐ AND NOT EVERYTHING BELONGS IN ONE. The editor offers a checkbox only for what
			// answers IsInterfaceAllowed; setting the flag on anything else would store a
			// membership no interface ever reads — a write that succeeds and means nothing, which
			// is worse than a refusal because there is nothing to notice.
			if (!object->IsInterfaceAllowed()) {
				failed.push_back(ibDataValue::String(ibString::Format(
					ibMcpText("%s (%s) - this kind does not appear in a command interface"),
					object->GetName(), object->GetClassName())));
				continue;
			}

			// ALREADY WHERE IT WAS ASKED TO BE — reported as done rather than as a change, so a
			// caller repeating itself does not see the application go modified for nothing.
			if (object->IsSetInterface(section->GetAppMetaId()) == !remove) {
				done.push_back(ibDataValue::String(object->GetName()));
				continue;
			}

			object->SetInterface(section->GetAppMetaId(), !remove);
			documentCame = documentCame || (!remove && object->GetClassType() == g_metaDocumentCLSID);

			done.push_back(ibDataValue::String(object->GetName()));
			changed = true;
		}

		if (changed)
			metaData->Modify(true);

		result.SetValue(ibT("section"), section->GetName());
		result.SetValue(ibT("id"), section->GetAppMetaId());
		result.AddField(remove ? ibT("removed") : ibT("included"), ibDataValue::Array(done));

		if (!failed.empty())
			result.AddField(ibT("refused"), ibDataValue::Array(failed));

		// ⭐ SEVERAL KINDS OF DOCUMENT AND NO ONE LIST OF THEM — said as a document comes in, which is when somebody is
		// thinking of who works in this section. The corpus had an article on journals all along, and an application of 175
		// documents was built without one: nothing said the word to somebody who had not asked for it (2026-12-31).
		if (documentCame) {
			std::vector<ibDataValue> documents;
			bool journal = false;
			for (const ibValueMetaObject* object : metaData->GetAnyArrayObject<ibValueMetaObject>({ g_metaDocumentCLSID, g_metaDocumentJournalCLSID })) {
				if (!object->IsSetInterface(section->GetAppMetaId()))
					continue;
				if (object->GetClassType() == g_metaDocumentJournalCLSID)
					journal = true;
				else
					documents.push_back(ibDataValue::String(object->GetName()));
			}
			if (!journal && documents.size() > 1) {
				result.AddField(ibT("documents"), ibDataValue::Array(documents));
				result.SetValue(ibT("documentsNote"), ibMcpText("These documents stand in this section each in a list of its own, "
					"and no journal of it shows them together. Where one person works with several of them in the order of time, "
					"make one: `pattern_read document-journals`."));
			}
		}

		if (!changed && failed.empty())
			result.SetValue(ibT("note"),
				ibMcpText("Everything named was already the way it was asked to be - nothing changed."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolSectionInclude);

//---------------------------------------------------------------------------
// section_content
//---------------------------------------------------------------------------

class ibMcpToolSectionContent : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("section_content"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		const ibString section = ArgSection().Text(params);

		return section.IsEmpty()
			? ibMcpText("reading the command interface")
			: ibString::Format(ibMcpText("reading what is in the section '%s'"), section);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("What each section holds - the checked boxes, read back. Without arguments it "
			"answers every section, which is the whole command interface and the fastest way to "
			"see what a person can actually reach. Objects belonging to NO section are listed "
			"separately: they are the ones nobody can open.\n"
			"Each item says WHERE on the section page it stands (`shownIn`): the platform's groups - "
			"'Navigation panel.Important', 'Navigation panel.Normal', 'Actions panel.Create', "
			"'Actions panel.Reports', 'Actions panel.Service' - or a CommandGroup the application "
			"declares. Those labels are the words a command's `Group` takes in metadata_set.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {  };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaDataApplicationBase* metaData = activeMetaData;

		if (metaData == nullptr || !metaData->IsOpen()) {
			refusal = ibMcpText("No application is open.");
			return false;
		}

		const ibString only = ArgSection().Text(params);

		if (!only.IsEmpty() && FindSection(metaData, only) == nullptr) {
			const std::vector<ibString> known = AllSectionNames(metaData);
			refusal = known.empty()
				? ibMcpText("This application declares no sections at all.")
				: ibString::Format(ibMcpText("No section is called '%s'. There is: %s."),
					only, ListNames(known));
			return false;
		}

		// EVERY OBJECT THAT COULD BE CHECKED IN, asked once — the membership lives on the object,
		// so this is a single pass no matter how many sections there are.
		const std::vector<ibValueMetaObject*> everything = metaData->GetAnyArrayObject();

		std::vector<ibDataValue> sections;
		std::vector<ibDataValue> homeless;

		// Which sections each object belongs to, accumulated in the same pass that fills them.
		std::function<void(ibValueMetaObjectSection*, const ibString&)> describe =
			[&](ibValueMetaObjectSection* section, const ibString& path) {

			if (section == nullptr || section->IsDeleted())
				return;

			const ibString here = path.IsEmpty()
				? section->GetName() : path + ibT(".") + section->GetName();

			if (only.IsEmpty() || stringUtils::IsSameAs(only, section->GetName())
				|| stringUtils::IsSameAs(only, here)) {

				std::vector<ibDataValue> items;

				// ⭐ WHERE ON THE PAGE EACH ONE STANDS — asked of the section the way its page asks it (the platform's
				// groups, then the declared ones), so this reads what a person will see and not a guess from the
				// item's kind. A catalog stands in two (its list under Normal, its create under Create); a command
				// filed under a group of the FORM command bar stands in none of the page's.
				std::map<const ibValueMetaObject*, std::vector<ibDataValue>> shownIn;
				auto note = [&shownIn](const std::vector<ibValueMetaObject*>& in, const ibString& label) {
					for (const ibValueMetaObject* object : in)
						shownIn[object].push_back(ibDataValue::String(label));
				};
				for (const ibInterfaceCommandSection area : g_platformCommandGroups) {
					std::vector<ibValueMetaObject*> in;
					section->GetInterfaceItemArrayObject(area, in);
					note(in, ibCommandGroupLabel(area));
				}
				for (const ibValueMetaObjectCommandGroup* group :
						metaData->GetAnyArrayObject<ibValueMetaObjectCommandGroup>(g_metaCommandGroupCLSID)) {
					if (group == nullptr || group->IsDeleted() || group->GetCategory() == ibCommandGroupCategory_FormCommandBar)
						continue;
					std::vector<ibValueMetaObject*> in;
					section->GetInterfaceItemArrayObject(group, in);
					note(in, group->GetLabel());
				}

				for (ibValueMetaObject* object : everything)
					if (object != nullptr && !object->IsDeleted()
						&& object->IsSetInterface(section->GetAppMetaId())) {

						std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
						entry->SetValue(ibT("name"), object->GetName());
						entry->SetValue(ibT("kind"), object->GetClassName());
						entry->SetValue(ibT("id"), object->GetAppMetaId());

						const auto where = shownIn.find(object);
						if (where != shownIn.end())
							entry->AddField(ibT("shownIn"), ibDataValue::Array(where->second));
						else
							entry->SetValue(ibT("shownIn"), ibMcpText("nowhere on the section page - its group is on a form's command bar"));

						items.push_back(ibDataValue::Child(entry));
					}

				std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
				entry->SetValue(ibT("section"), here);
				entry->SetValue(ibT("id"), section->GetAppMetaId());
				entry->AddField(ibT("count"), ibDataValue::Int((std::int64_t)items.size()));
				entry->AddField(ibT("items"), ibDataValue::Array(items));

				sections.push_back(ibDataValue::Child(entry));
			}

			for (ibValueMetaObjectSection* child : section->GetInterfaceArrayObject())
				describe(child, here);
		};

		for (ibValueMetaObjectSection* object : metaData->GetAnyArrayObject<ibValueMetaObjectSection>(g_metaSectionCLSID))
			describe(object, ibEmptyString);

		// ⭐ THE ANSWER THAT MATTERS MOST, and only this walk can give it: what nobody can reach.
		// Asked only of a whole reading — narrowed to one section, "belongs to no section" would
		// be a different question wearing the same word.
		if (only.IsEmpty()) {

			std::set<ibAppMetaId> everySection;

			for (ibValueMetaObjectSection* object : metaData->GetAnyArrayObject<ibValueMetaObjectSection>(g_metaSectionCLSID))
				CollectSectionIds(object, everySection);

			for (ibValueMetaObject* object : everything) {

				if (object == nullptr || object->IsDeleted())
					continue;

				// 🛑 ASKED OF THE OBJECT, which is what the section EDITOR already does. This used
				// to report every metaobject that was not in a section — and most of them never
				// could be: a shared module, a language, a role are not things a person opens
				// from a command interface. The count came out alarming and wrong, and it was
				// repeated as if it meant something.
				//
				// `IsInterfaceAllowed` is the same question the editor's tree is built from
				// (interfaceEditor.cpp), so this list and those checkboxes cannot disagree — and
				// a metatype added later answers for itself instead of being missed by a list
				// somebody forgot to extend. The section test that used to be here was one entry
				// of exactly such a list.
				// …and of those, only what is reached ONLY from a section (`IsInterfaceRequired`): an enumeration is
				// picked in the fields that hold it, a shared command filed under the form command bar stands on forms.
				// The object's answer, so the database audit (mcpToolDatabase) and this list cannot disagree.
				if (!object->IsInterfaceRequired())
					continue;

				bool anywhere = false;

				for (const ibAppMetaId& id : everySection)
					if (object->IsSetInterface(id)) {
						anywhere = true;
						break;
					}

				if (!anywhere) {
					std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
					entry->SetValue(ibT("name"), object->GetName());
					entry->SetValue(ibT("kind"), object->GetClassName());
					entry->SetValue(ibT("id"), object->GetAppMetaId());
					homeless.push_back(ibDataValue::Child(entry));
				}
			}

			result.AddField(ibT("inNoSection"), ibDataValue::Array(homeless));

			if (!homeless.empty())
				result.SetValue(ibT("note"),
					ibMcpText("Those belong to no section, so nobody can open them in the running "
					  "application. section_include puts them somewhere."));
		}

		result.AddField(ibT("sections"), ibDataValue::Array(sections));

		if (sections.empty())
			result.SetValue(ibT("note"),
				ibMcpText("This application declares no sections - there is no command interface yet."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolSectionContent);
