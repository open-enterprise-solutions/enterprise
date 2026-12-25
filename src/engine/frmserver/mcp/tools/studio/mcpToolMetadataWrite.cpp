////////////////////////////////////////////////////////////////////////////
//	Description : the metadata tools — changing what is there
////////////////////////////////////////////////////////////////////////////
//
// The verbs belong to the metadata (metaCollection/metaIntrospect.h); this file
// is the door and the wording. Reading lies beside the common tools
// (mcpToolMetadata.cpp), where a person in the application can ask too.
//
// THE APPLICATION IS THE ACTIVE ONE. A tool runs inside the session that
// started the server, in a host that has exactly one application open, and
// changing THAT one is the job — so the entry point resolves it here and hands
// it down. The mechanism below still takes it as an argument, which is what
// keeps it testable and keeps the assumption in one visible place.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"
#include "frmserver/mcp/tools/mcpToolMetadata.h"
#include "backend/metaCollection/attribute/metaAttributeObject.h"   // anything that DECLARES a type
#include "backend/metaCollection/genericData.h"        // the owner lays a new form out
#include "backend/metaCollection/metaTemplateObject.h" // …a template's kind, and a query is the other place a name is said
#include "backend/metaCollection/partial/dataReport.h"  // …whose owner is told about it, as with a form
#include "backend/metaCollection/metaFormObject.h"
#include "backend/metaCollection/metaIntrospect.h"
#include "backend/metaCollection/metaModuleObject.h"   // the standard handlers a module may implement
#include "backend/metaCollection/metaObject.h"
#include "backend/metadataApplication.h"
#include "backend/metadataSerialization.h"
#include "backend/objCtor.h"                          // ibCtorMetaValueType — a reference type by name
#include "backend/propertyManager/property/propertyList.h"   // a form is asked WHICH KIND — the owner fills the list
#include "backend/propertyManager/propertyObject.h"   // GetProperty(idx) — what can be set
#include "backend/propertyManager/property/variant/variantType.h"   // ibVariantAttribute — a value that hides a type description
#include "backend/propertyManager/property/propertyCalcSchedule.h"          // a calculation register's schedule — and what each part of it may be
#include "backend/propertyManager/property/variant/variantCalcSchedule.h"   // …and the value that carries it
#include "backend/propertyManager/property/propertyChoiceLink.h"            // how a field is chosen — and what each part of THAT may be
#include "backend/propertyManager/property/variant/variantChoiceLink.h"     // …and the two values that carry it
#include "backend/choiceHolder.h"                                           // …and the fields they may name
#include "backend/choiceLinkResolver.h"               // choice_preview asks the resolver a control asks
#include "backend/metaCollection/partial/commonObject.h"   // …of a record made new: an object, a register's record
#include "backend/metaCollection/table/metaTableObject.h"  // …or a row of a tabular section
#include "backend/system/value/valueDynamicList.h"    // …and opens the list a choice form opens
#include "backend/restructureInfo.h"                  // the ledger an object complains into
#include "core/description/typeDescription.h"                  // …and the description it hides
#include "core/description/compositionDescription.h"           // ibTitleFromName - a created name read out loud, as the corpus is searched
#include "protocol/protocolStudio.h"                           // ibProperties::FullTextSearch - a predefined field's node
#include <algorithm>    // std::find — a list offered once
#include <functional>   // choice_preview — the one write a new record is filled through

namespace {

using namespace ibMcpMetadata;

// WHAT THE OBJECT ITSELF COMPLAINS ABOUT.
//
// Every metaobject already knows when it is not fit to be stored — an
// accumulation register with nobody recording into it says "Doesn't have any
// recorder" — and it says so in the platform's own words, into the
// restructuring ledger. Nothing here invents a list of rules: the rules are
// wherever they were already written, and this only asks.
//
// ⚠ The ledger is process-wide, so it is emptied before the question and after
// it. In a studio session nothing else is writing to it at that moment; a
// batch apply would want its own, which is a reason not to call this during one.
std::vector<ibString> Complaints(ibValueMetaObject* object)
{
	std::vector<ibString> found;
	if (object == nullptr)
		return found;

	ibRestructureInfo& ledger = ibMetaDataApplicationBase::GetRestructureInfo();
	ledger.Clear();

	try {
		object->OnSaveMetaObject(0);
	}
	catch (...) {
		// A refusal that throws is still a refusal; whatever reached the ledger
		// before it threw is what we came for.
	}

	for (const ibRestructureInfo::Entry& entry : ledger) {
		if (entry.type == ibRestructure::error || entry.type == ibRestructure::warning)
			found.push_back(entry.descr);
	}

	ledger.Clear();
	return found;
}

// The one argument this file both declares AND reads — which is what makes spelling it here
// legitimate. `id`, `value` and `language` are read by the shared doors and declared beside them.
const ibArg& ArgProperty()
{
	static const ibArg s_property(ibT("property"), ibArg::Kind::Text,
		ibMcpText("The property's name, spelled as metadata_get shows it - 'Type', 'Synonym', 'Comment'..."),
		/*required*/ true);
	return s_property;
}

const ibArg& ArgAcceptsId()
{
	static const ibArg s_id(ibT("id"), ibArg::Kind::Whole,
		ibMcpText("An existing object, as NodeId - what IT holds and what it is still missing. Omit for "
		  "the application root, or pass `kind` instead to ask about a kind."));
	return s_id;
}

const ibArg& ArgAcceptsKind()
{
	static const ibArg s_kind(ibT("kind"), ibArg::Kind::Text,
		ibMcpText("A KIND, spelled the way a script writes it - Catalog, Document, Attribute. Answers what "
		  "one of those would hold BEFORE you make one: an empty one is built where it would live, "
		  "asked, and dropped, so nothing is created in the application. Metadata is built "
		  "tree-wise, so a kind that lives INSIDE something needs `parentId` - an attribute under "
		  "a catalog holds different things from one under a register."));
	return s_kind;
}

const ibArg& ArgPosition()
{
	static const ibArg s_a(ibT("position"), ibArg::Kind::Whole,
		ibMcpText("Where the object goes among the objects of its kind under the same parent, counted "
			  "from 0 - the place in `order`."), /*required*/ true);
	return s_a;
}

const ibArg& ArgParentId()
{
	// One spelling for the whole surface: every other multi-word argument here is camelCase
	// (`typeId`, `sinceMinutes`, `rowSpan`), and this was the last one carrying an underscore.
	static const ibArg s_a(ibT("parentId"), ibArg::Kind::Whole,
		ibMcpText("Where it goes, as NodeId from a previous answer - a catalog's id to add an "
			  "attribute to it. Omit for a top-level object."));
	return s_a;
}

// ⭐⭐ THE SAME ARGUMENT, REQUIRED — for the verbs that CREATE, where it is an identity question
// rather than a tidiness one. Paired with the plain one above the way ArgKind / ArgKindOptional
// already are: a reader asks by id OR by kind and name, so there the name may be absent.
//
// A generated name — `Catalog1` — is a convenience for a person who has the property panel open and
// will type over it in a second. A caller on this door has neither, and always knows what the thing
// is called; what an omitted name actually buys is a CREATE WITH NO IDENTITY, and a call with no
// identity cannot be recognised as one that already happened.
//
// 🛑 Which is how three unnamed shared modules were left in somebody's application (2026-08-31):
// the call timed out, the caller read a refusal, asked again, and nothing about the second request
// said it was the first one. Of every writing verb on this server only the CREATING ones can do
// that — the rest are addressed by id or by content, so a repeat lands on the same state — and of
// those, this was the one that could be called with no name at all.
const ibArg& ArgNameRequired()
{
	static const ibArg s_a(ibT("name"), ibArg::Kind::Text,
		ibMcpText("What to call it. REQUIRED here: the object is addressed by this name afterwards, "
			  "and a create carrying no name cannot be told apart from a repeat of itself - which "
			  "is how an application ends up with two of something. The studio's own Add makes "
			  "one up because a person is about to type over it; you are not."), /*required*/ true);
	return s_a;
}

const ibArg& ArgNote()
{
	static const ibArg s_a(ibT("note"), ibArg::Kind::Text,
		ibMcpText("Why this object exists, how it works inside and what was decided - markdown, for "
			  "whoever builds the application next. Write it AS you create: the reasons are never "
			  "cheaper to record than now, and mcp_search reads it - a question about this object's "
			  "job lands here."));
	return s_a;
}

const ibArg& ArgHelp()
{
	static const ibArg s_a(ibT("help"), ibArg::Kind::Text,
		ibMcpText("What the person USING the application should read about this, on F1 - in the words "
			  "they ask with ('how much is left in each warehouse'), because mcp_search answers a "
			  "question in those words with the object whose help speaks to it."));
	return s_a;
}

const ibArg& ArgProperties()
{
	static const ibArg s_a(ibT("properties"), ibArg::Kind::Node,
		ibMcpText("Properties to set on the new object, by name - {\"FormType\": 2}. "
			  "Each is placed the way metadata_set places it, so a property with a closed set "
			  "takes one of its ids or one of its words, in the studio's language. The answer "
			  "lists every property the object has, with what each accepts, so one call is enough "
			  "to learn the rest. Passing any of these also means the platform will not stop to "
			  "ASK: a form, which a click answers in a dialog, is created outright."));
	return s_a;
}

const ibArg& ArgType()
{
	static const ibArg s_a(ibT("type"), ibArg::Kind::Text,
		ibMcpText("The type's name: String, Number, Date, Boolean, or a reference type like "
			  "CatalogRef.Goods / DocumentRef.GoodsReceipt - or a whole kind's family, CatalogRef / "
			  "DocumentRef (any catalog's item, any document), or AnyRef (any reference at all)."));
	return s_a;
}

// ⭐⭐ A WHOLE TYPE DESCRIPTION, TAKEN BACK IN THE SHAPE IT WAS GIVEN.
//
// `type` above states ONE type in a word, which is the ordinary case and is what a person would
// say. It cannot state a COMPOSITE type — several types at once, each with its own qualifiers —
// and that is not a gap to be filled with more arguments: the description already writes itself
// and already reads itself back. So the second road is the round trip.
//
// The example in the schema is an EMPTY description, written by the same reader that will take the
// filled-in one — Max, 2026-09-01: *"get the type out of a value, write it, lay it out as JSON,
// work on it and throw it back."*
const ibArg& ArgTypeShape()
{
	static const ibArg s_a(ibT("description"), ibArg::Kind::Node,
		ibMcpText("The whole type description, in the shape metadata_get and metadata_set_type answer "
		  "with - use this instead of `type` for a COMPOSITE type, where a single name cannot say "
		  "what is held. Read one, change it, send it back."),
		/*required*/ false, std::vector<ibString>(),
		[](ibDataValue& shape) {
			return ibTypeDescriptionMemory::WriteNode(shape, ibTypeDescription());
		});
	return s_a;
}

const ibArg& ArgLength()
{
	static const ibArg s_a(ibT("length"), ibArg::Kind::Whole, ibString::Format(
		ibMcpText("For String - how many characters, from 0 (no limit) to %d; more is refused, not cut. Default 10."),
		MAX_LENGTH_STRING));
	return s_a;
}

const ibArg& ArgPrecision()
{
	static const ibArg s_a(ibT("precision"), ibArg::Kind::Whole, ibString::Format(
		ibMcpText("For Number - total digits, from 0 (no limit) to %d; more is refused, not cut. Default 10."),
		MAX_PRECISION_NUMBER));
	return s_a;
}

const ibArg& ArgScale()
{
	static const ibArg s_a(ibT("scale"), ibArg::Kind::Whole,
		ibMcpText("For Number - digits after the point, from 0 to the precision. Default 0."));
	return s_a;
}

const ibArg& ArgAllowedLength()
{
	static const ibArg s_a(ibT("allowedLength"), ibArg::Kind::Text,
		ibMcpText("For String - Fixed pads a shorter string with spaces to its length (a CHAR column), Variable keeps it "
			"as written. Not given, the field keeps the one it has; a string of no limit (length 0) is always Variable."),
		/*required*/ false, { ibT("Variable"), ibT("Fixed") });
	return s_a;
}

const ibArg& ArgNonNegative()
{
	static const ibArg s_a(ibT("nonNegative"), ibArg::Kind::Flag,
		ibMcpText("For Number - true takes no value below zero: one is written as 0, and the values already stored are "
			"made 0 when the application is applied. Not given, the field keeps the one it has."));
	return s_a;
}

const ibArg& ArgDateFraction()
{
	static const ibArg s_a(ibT("dateFraction"), ibArg::Kind::Text,
		ibMcpText("For Date - what it holds: the day alone (Date), the time of day alone (Time), or both (DateTime). "
			"Not given, the field keeps the one it has."),
		/*required*/ false, { ibT("Date"), ibT("Time"), ibT("DateTime") });
	return s_a;
}

const ibArg& ArgTypeId()
{
	static const ibArg s_a(ibT("typeId"), ibArg::Kind::Whole,
		ibMcpText("The type's id instead of its name - steadier, because a reference type's NAME "
			  "contains the object's name and a rename breaks it. type_list gives both."));
	return s_a;
}

// ⭐⭐ A RELATIONSHIP ASKED FOR AT CREATION GOES THROUGH THE VERB FOR RELATIONSHIPS — metadata_bind, called
// as it is on the wire. A property whose value is a SET of metaobjects (`ListRegisterRecord`, `ListOwner`,
// `ListGeneration`) has two ends: a document posting to a register IS the register taking that document as a
// recorder, and the second end is made only when the property is told its value CHANGED. Placed the way a
// plain value is placed, the set was edited inside the value the property already held — old and new one
// object, no difference to tell — so a document created with `ListRegisterRecord` posted to no register, and
// the register said "Doesn't have any recorder" later and elsewhere (measured 2026-09-04,
// open-enterprise-solutions/enterprise#84). metadata_set refuses a set and names metadata_bind; a create
// has nothing to refuse — the caller said what it wants — so it takes the same door.
//
// One name or a list of names; each is ADDED, as metadata_bind adds. Answers why not, or nothing.
ibString BindAtCreation(ibValueMetaObject* created, const ibString& property, const ibDataValue& value)
{
	std::vector<ibString> targets;

	if (value.Kind() == ibDataKind::String)
		targets.push_back(value.AsString());
	else if (value.Kind() == ibDataKind::Array) {
		for (const ibDataValue& one : value.AsArray()) {
			if (one.Kind() != ibDataKind::String)
				return ibString::Format(ibMcpText("'%s' takes the NAMES of what to bind - a list of strings."), property);
			targets.push_back(one.AsString());
		}
	}
	else {
		return ibString::Format(ibMcpText("'%s' takes the NAME of what to bind, or a list of names."), property);
	}

	const ibMcpTool* bind = ibFindMcpTool(ibT("metadata_bind"));
	if (bind == nullptr)
		return ibString::Format(ibMcpText("'%s' is a relationship, and metadata_bind, which places one, is not in this build."), property);

	for (const ibString& target : targets) {
		ibDataNode params;
		params.SetValue(ibT("id"), created->GetAppMetaId());
		params.AddField(ibT("property"), ibDataValue::String(property));
		params.AddField(ibT("target"), ibDataValue::String(target));

		ibDataNode answer;
		ibString why;
		if (!bind->Call(params, answer, why))
			return why;
	}
	return ibEmptyString;
}

} // namespace


//---------------------------------------------------------------------------
// metadata_create
//---------------------------------------------------------------------------
//
// THE SAME DOOR THE BUTTON USES. ibMetaData::CreateMetaObject is what
// ibApplicationTree::NewItem calls when a person picks *Add* — naming,
// lifecycle hooks, the modified flag, all of it. Nothing is re-implemented here;
// what this adds is only the two things a click gets from its surroundings: WHO
// the parent is (a selection, for a person) and telling the tree afterwards.
//
// ⭐ THE GATE IS THE PARENT'S OWN ANSWER. `ResolveChild` / `FilterChild` is what
// a metaobject says about what may live inside it — the same question the
// studio's menu is built from. No list here decides what goes where, so a
// metatype that becomes legal somewhere becomes creatable here on the same day.
//
// ⭐ NEARLY THAT NAME, ALREADY HERE. Two names are neighbours when one contains the other or they
// share five leading characters, compared without case. Deliberately dumb: the case this exists for
// is `Organization` beside a catalog `Organisations`, which diverge at the SIXTH letter — no
// equality, no substring and no plural rule reaches it, and anything cleverer would start being
// wrong without saying so.
bool NearlyTheSameName(const ibString& a, const ibString& b)
{
	const ibString left = a.Lower(), right = b.Lower();
	if (left.IsEmpty() || right.IsEmpty())
		return false;
	if (left.Contains(right) || right.Contains(left))
		return true;

	const size_t limit = std::min(left.length(), right.length());
	size_t shared = 0;
	while (shared < limit && left[shared] == right[shared])
		shared++;
	return shared >= 5;
}

// …and the walk that finds them. The whole tree, skipping the object just created and everything
// under it: a fresh attribute is not its own neighbour, and its owner is the thing it was asked to
// live in rather than a coincidence worth reporting.
void CollectNeighbours(const ibValueMetaObject* node, const ibValueMetaObject* skip,
	const ibString& name, std::vector<ibDataValue>& into)
{
	if (node == nullptr || node == skip || into.size() >= 8)
		return;

	for (unsigned int idx = 0; idx < node->GetChildCount(); idx++) {

		const ibValueMetaObject* child = node->GetChild(idx);
		if (child == nullptr || child == skip || child->IsDeleted())
			continue;

		if (NearlyTheSameName(name, child->GetName()) && into.size() < 8) {
			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("id"), child->GetAppMetaId());
			entry->SetValue(ibT("name"), child->GetName());
			entry->SetValue(ibT("kind"), child->GetClassName());
			// WHERE IT BELONGS — the half that turns "something similar exists" into a decision.
			if (const ibValueMetaObject* owner = child->GetParent())
				entry->SetValue(ibT("in"), owner->GetName());
			into.push_back(ibDataValue::Child(entry));
		}

		CollectNeighbours(child, skip, name, into);
	}
}

void SayNeighbours(ibMetaData* metaData, const ibValueMetaObject* created, ibDataNode& result)
{
	if (metaData == nullptr || created == nullptr)
		return;

	std::vector<ibDataValue> neighbours;
	CollectNeighbours(metaData->GetRootMetaObject(), created, created->GetName(), neighbours);
	if (neighbours.empty())
		return;

	result.AddField(ibT("similar"), ibDataValue::Array(neighbours));
	// ⚠ A REMARK, NOT A REFUSAL. The object is made and the name is legal; this is the one thing the
	// application knows that the caller may not, said once, in the only breath where acting on it
	// is still cheap. Stating the reference spelling as a PATTERN rather than as advice about this
	// particular object keeps it honest: whether the new thing should point at a neighbour is a
	// question about the model, and nothing here is entitled to answer it.
	result.SetValue(ibT("similarNote"), ibMcpText(
		"This application already holds objects by nearly this name - listed above with their kind "
		"and where they live. If the new object was meant to POINT AT one of them rather than stand "
		"beside it, that is a type: `<kind>Ref.<name>`, set with metadata_set_type. If it was meant "
		"to be its own thing, nothing here is wrong."));
}

// ⭐⭐ AND WHERE THE CORPUS SPEAKS OF A THING BY THAT NAME - the entries, by name, an object called so is usually built
// by. The corpus held the salary as a periodic register, the contract with its settlement key and the total in the
// form's footer, and a model built a catalog with a salary attribute and a total rewritten before writing, because
// nothing between the create and the shape pointed there (Max, 2026-11-25: "the memory is the platform").
//
// The corpus's own search (ibMcpFindInside, as mcp_search asks it) with the name read out loud - `EmployeesOfOrganisations`
// is one word to a search - and its first three entries: it ranks the entries most about the words first. The notes and
// the syntax helper answer the same search and are not what this says.
void SayPatterns(const ibValueMetaObject* created, ibDataNode& result)
{
	if (created == nullptr)
		return;

	std::vector<ibDataValue> places;
	ibMcpFindInside(ibTitleFromName(created->GetName()), places);

	std::vector<ibDataValue> patterns;
	std::vector<ibString> named;
	for (const ibDataValue& place : places) {

		const std::optional<ibDataNode> node = place.AsChild();
		const std::optional<ibDataValue> pattern = node ? node->FindField(ibT("pattern")) : std::nullopt;
		if (!pattern || pattern->Kind() != ibDataKind::String)
			continue;

		if (std::find(named.begin(), named.end(), pattern->AsString()) != named.end())
			continue;

		named.push_back(pattern->AsString());
		patterns.push_back(ibDataValue::String(pattern->AsString()));
		if (patterns.size() == 3)
			break;
	}

	if (patterns.empty())
		return;

	result.AddField(ibT("patterns"), ibDataValue::Array(patterns));
	result.SetValue(ibT("patternsNote"), ibMcpText(
		"The pattern corpus speaks of things by this name in the entries above - read them before adding "
		"attributes: pattern_read {name}. Which shape a value takes is decided there (a value with a history "
		"is a register, a total of rows is its section's `Total<Column>`, a field of what a row points at is a column "
		"through the reference), and it costs least to change now."));
}

class ibMcpToolMetadataCreate : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("metadata_create"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("creating %s '%s'"),
			ArgKind().Text(params),
			ArgName().Text(params));
	}

	ibString GetDescription() const override
	{
		// ⚠ AND THE ISSUE NUMBER STAYS HERE, OUT OF THE TEXT BELOW. This goes out in every
		// tools/list, to a client that cannot read our tracker; the gap is STATED there, which is
		// the part a caller can act on. A number adds nothing to that reader and stops being true
		// the day the issue closes. See open-enterprise-solutions/enterprise#84.
		return ibMcpText("Add a metadata object, exactly as the studio's Add command does. Answers with "
			"the new object in full, so its id and its empty fields are known without asking "
			"again. Refuses when the kind may not live under that parent.\n"
			"AN ATTRIBUTE IS THE LAST SHAPE TO REACH FOR, so read `pattern_read` `metadata-craft` first. A value "
			"with a history (a salary, a price) is a periodic register. A total of a document's rows is its "
			"section's own field, `Total<Column>`, bound on the form ('Object.Goods.TotalAmount' - form_source "
			"lists them) - not stored, not computed. A field of what a reference points at is reached "
			"through the reference, not copied in.\n"
			"THE FIRST ONE BECOMES THE DEFAULT: the first composer of a report is the one it opens "
			"with, and the first form of each kind is that kind's default form - so a single "
			"composer or a single form needs nothing further. A LATER one does not take over; to "
			"move it, metadata_set the owner's `DefaultComposer` / `DefaultFormObject` / "
			"`DefaultFormList` (and so on) by NAME - they are ordinary lists, and metadata_get "
			"shows the candidates. A form's MAIN ATTRIBUTE is not one of these: it is set with "
			"form_attribute.\n"
			"A RELATIONSHIP whose value is a set of metaobjects - a document's `ListRegisterRecord`, "
			"`ListOwner`, `ListGeneration` - takes the NAME of what to bind or a list of names "
			"(`{\"ListRegisterRecord\": [\"Stock\", \"Settlements\"]}`), and each is placed through "
			"metadata_bind, so the other end learns it too: the register takes the document as its "
			"recorder.\n"
			"A DECLARED SUBSCRIPTION TO AN EVENT - a routine that must run whenever any of many objects "
			"raises it: before every document is written, whenever a catalog item is copied, whenever a "
			"list form is got - is an `EventHandler`, a top-level kind. Nothing in the objects themselves "
			"is edited, and who subscribes to what is read off the handlers, not out of the code. Its "
			"`Source` says who raises the event: "
			"metadata_set_type with one type - a single object's (`CatalogObject.Goods`) or a whole "
			"kind's (`DocumentObject` is every document's object, `CatalogManager` every catalog's "
			"manager) - or several at once through `description`, which keeps only the events every one "
			"of them raises by the same name and with as many arguments. Its `Event` is set with "
			"metadata_set; metadata_get lists the choices, which follow the source. Its own module - the "
			"id in the `HandlerModule` property - is prepared with the procedure, named as the event and "
			"taking `Source` before the event's own arguments: `Procedure BeforeWrite(Source, Cancel)`. "
			"It runs after the source's own module, with the same arguments, so a `Cancel` set in it "
			"cancels the write.\n"
			"AN ADDRESS ANOTHER SYSTEM CALLS - a webhook, a REST endpoint - is an `HTTPService`, a "
			"top-level kind: its `RootURL` is the segment after /es/ in the address the web server "
			"publishes the base under, once the service is registered among the base's web addresses "
			"(address_register). Inside it go `URLTemplate`s (`Template`: `/Transfer/{id}`, `/*`) "
			"and inside each template its `HTTPServiceMethod`s (`HTTPMethod`: Get, Post, ... or Any; "
			"`Handler`: a function of the service's own module, the id in its `ServiceModule` property, "
			"which is prepared with `Function <Handler>(Request)`). The handler is given an "
			"HTTPServiceRequest and returns an HTTPServiceResponse; pattern_read `http-services` says the rest.\n"
			"A SCREEN THAT ACTS OR SHOWS ACROSS MANY OBJECTS AND KEEPS NOTHING OF ITS OWN - a dashboard, a "
			"workplace, a loading or upload screen, a bulk action over a selection - is a `DataTool`, a top-level "
			"kind. A document records that something happened and stays as its evidence; a report only reads and "
			"answers a question; a data tool does or shows, and leaves only what it did. Its attributes and "
			"tabular sections are the screen's fields. Its form is made under it with `FormType` `FormDataTool` "
			"and reaches it through the form's main attribute, `Object`. The work goes in the data tool's object "
			"module as Public procedures the form calls - `Object.ReadFigures()` in the form's `OnOpen`, or in the "
			"Action of a form command (form_add with `command`, form_set `Action`, a Button bound to it by "
			"form_bind `Command`). Which of the kinds of data tool a request asks for is pattern_read `shapes`; a "
			"dashboard the start page shows is `home-page`.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgKind(), ArgParentId(), ArgNameRequired(), ArgNote(), ArgHelp(), ArgProperties(),
			ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = ibMcpMetaDataNamed(params, refusal);
		if (metaData == nullptr)
			return false;

		const ibString kind = ArgKind().Text(params);
		// ⚠ A COMPOSER IS A TEMPLATE OF THE COMPOSER KIND since 2026-11-03 — the word stays, for whoever learnt it, and
		// makes a template of that kind (its kind, set below).
		const bool composerKind = kind.IsSameAs(ibT("Composer"), false);
		const ibClassId clsid = composerKind ? g_metaTemplateCLSID : ibResolveMetaKind(metaData, kind);
		if (clsid == 0) {
			refusal = ibString::Format(
				ibMcpText("'%s' is not a kind of metadata object in this application."), kind);
			return false;
		}

		// WHERE IT GOES. No parent named means the top level, which is the
		// application's own root object — the same thing a click gets by
		// walking up from a group row.
		ibValueMetaObject* parent = nullptr;
		if (auto parentId = params.FindField(ArgParentId().Name())) {
			if (parentId->Kind() == ibDataKind::Number) {
				parent = ibFindMetaObjectById(metaData, parentId->AsInt());
				if (parent == nullptr) {
					refusal = ibString::Format(ibMcpText("Nothing in this application has id %s."),
						parentId->AsNumber().ToString());
					return false;
				}
			}
		}

		if (parent == nullptr)
			parent = metaData->GetRootMetaObject();

		if (parent == nullptr) {
			refusal = ibMcpText("This application has no root to add to.");
			return false;
		}

		// THE GATE, asked of the parent itself.
		if (!parent->FilterChild(clsid)) {
			refusal = ibString::Format(
				ibMcpText("A %s cannot be added to '%s'."), kind, parent->GetName());
			return false;
		}

		// 🛑⭐ A SHARED MODULE IS A SUBJECT, NOT A PLACE — `Ledger`, `Lots`, `Settlements`, `Pricing`; never `Common`,
		// `Utils`, `Helpers`. A module named by a place takes whatever comes next, and in an assistant's hands it took
		// everything: a demo's postings, its FIFO, its defaults, a sale's credit line and a map's lookups in one
		// `Common`, the invoice in a shared `Printing` (Max, 2026-12-17: "it is a dead end — where does it come
		// from?"). The rule stood in the corpus (`naming`) and nothing led there; this door is where every module is
		// born, so it says it. An object's own code — its printed forms, its defaults — is its MANAGER's.
		if (clsid == g_metaSharedModuleCLSID) {
			static const ibChar* const s_places[] = { ibT("Common"), ibT("General"), ibT("Utils"), ibT("Utilities"),
				ibT("Helpers"), ibT("Helper"), ibT("Tools"), ibT("Misc"), ibT("Shared"), ibT("Global"), ibT("Functions") };
			ibString word = ArgName().Text(params);
			while (!word.IsEmpty() && word.Last() >= ibT('0') && word.Last() <= ibT('9'))
				word.RemoveLast();
			for (const ibChar* place : s_places) {
				if (!word.IsSameAs(place, false))
					continue;
				refusal = ibString::Format(ibMcpText("A shared module is named by its SUBJECT, not by a place: '%s' "
					"would take whatever comes next. Name what it is about - Ledger, Lots, Settlements, Pricing, "
					"ExchangeRates - one module a subject. And an object's own code - its printed forms, its "
					"defaults, its checks - goes in its MANAGER module, not a shared one (pattern_read naming, "
					"printing). Nothing was created."), ArgName().Text(params));
				return false;
			}
		}

		// ⭐ SOME OBJECTS ASK THE PERSON A QUESTION WHEN THEY ARE CREATED, and a
		// form is the first of them: it opens a dialog to be told WHICH KIND of
		// form it is. That is right for a click — the developer is standing there —
		// and impossible for a tool, which has no person and no main thread: the
		// modal box tripped wx's "only the main thread may do this" assertion and
		// took the call down (2026-08-30).
		//
		// The platform's own answer is the flag. `runObject = false` takes the PASTE
		// path — the road an object travels when it arrives with its decisions
		// already made — and asks nothing. So the answers come as arguments instead,
		// and the object is created the quiet way when they do.
		//
		// Narrow on purpose: without an answer to give, the ordinary road stands.
		// ⭐ "THE CALLER HAS ANSWERS" is what suppresses the dialog, and it is now asked in general
		// rather than of one property: a create that carries properties is a create nobody needs to
		// be asked about. It used to be `formType was passed`, which is the same rule written for
		// the single case somebody happened to need first.
		//
		// ⭐⭐ AND A NAME IS AN ANSWER TOO. The real question is not "were properties passed" but
		// "is this call still going to finish the object" — and a caller that asked for a name is,
		// because CreateMetaObject makes it under a generated one and the rename happens below.
		//
		// 🛑 OTHERWISE ONE ACT IS ANNOUNCED AS TWO: a watcher saw `created Catalog 'Catalog1'` and
		// then `renamed Catalog 'SwCat'` for a single create, the first line naming an object that
		// never existed under that name for any purpose (2026-09-01, reading the assistant's own
		// event log). A stage is a statement about a finished thing.
		//
		// ⭐ AND SINCE `name` BECAME REQUIRED (ArgNameRequired, for the identity reason written
		// there), that answer is always present: the gate refuses the call before this line when it
		// is missing. So the dialog is never the road here, and the condition that used to weigh it
		// is gone rather than left standing as something that cannot be false.
		ibValueMetaObject* created = metaData->CreateMetaObject(clsid, parent, /*runObject*/ false);
		if (created == nullptr) {
			refusal = ibString::Format(ibMcpText("The %s could not be created."), kind);
			return false;
		}

		// ⭐⭐ THE PROPERTIES ARE THE OBJECT'S OWN, ASKED OF THE OBJECT THAT WAS JUST MADE.
		//
		// This used to be sixty lines about ONE property of ONE metatype: `formType` had its own
		// argument, its own schema entry, its own choice matching and its own three refusals. Every
		// other property a caller might want set at creation had none of that, and the next one
		// would have needed a second copy — which is the hardcode that drifts: a property renamed
		// in the platform leaves a tool naming something that no longer exists, and it compiles.
		//
		// So the tool knows only the HEADER — kind, parent, name — and everything past it is
		// handed over as a map and placed through the same door metadata_set uses. Which properties
		// exist, which words each accepts, and whether a value is legal are all the created
		// object's answers; the answer below reports its whole property list, so a caller learns
		// what it may set from the object rather than from this file.
		if (auto wanted = params.FindChild(ArgProperties().Name())) {

			std::vector<ibDataValue> refused;

			// 🛑 AND THE ONES WRITTEN AS AN OBJECT COUNT TOO: a caption in every language, a picture in
			// its own shape. A node keeps a child value in its PROPERTY area rather than among its
			// fields (jsonProvider.cpp puts every one there), so walking the fields alone passed over
			// them IN SILENCE - `properties: {Synonym: {en: ...}, Picture: {Type: 1, ...}}` made the
			// object with neither, and the answer carried no refusal to say so, because nothing had
			// been refused: nothing had been SEEN (2026-09-22, giving a command group its caption and
			// its printer, then finding both empty).
			// One set since 2026-10-26: the fields are all of them.
			for (const auto& field : wanted->Fields()) {

				ibProperty* property = created->GetProperty(field.first);

				// SAID, NOT SWALLOWED: the object stands either way, and a caller that asked for a
				// property it did not get would go on believing it was set.
				ibString why;

				ibPropertyChoiceList offered;
				if (property == nullptr) {
					why = ibString::Format(ibMcpText("'%s' has no property called '%s'."),
						created->GetName(), field.first);
				}
				else if (property->GetValueList(offered) == ibPropertyChoiceMode::Mult) {
					// A SET OF METAOBJECTS — a relationship with two ends; see BindAtCreation. The same
					// test metadata_set refuses one by.
					why = BindAtCreation(created, property->GetName(), field.second);
				}
				else {
					// One entry, in the shape ibMcpSetProperty reads — the same one metadata_set
					// hands it, so a word from a closed set, a relationship by name and a plain
					// value all behave here exactly as they do there.
					//
					// ⚠ AND A VALUE THAT IS AN OBJECT GOES WHERE THAT DOOR LOOKS FOR IT: a caption in
					// every language and a picture in its own shape are read with FindChild, which
					// searches the PROPERTY area, while a scalar is read with FindField. Handed over as
					// a field, the caption fell through to the plain write and the platform answered
					// `wrong value kind (expected 4, got 6)` — a type mismatch at a caller who had sent
					// exactly the shape it was given (2026-09-22).
					ibDataNode one;
					if (field.second.Kind() == ibDataKind::Child)
						one.SetProperty(ibT("value"), field.second);
					else
						one.AddField(ibT("value"), field.second);

					// ⚠ AND A PROPERTY THAT THROWS IS STILL ONE PROPERTY REFUSED. The platform raises on a
					// value it cannot take, and let out of here that ends the whole call — with the object
					// already made and named by the platform, so a create that answered with an error left
					// `CommandGroup2` standing in the tree (2026-09-22). Said as a refusal instead, beside
					// the others, which is what the rest of this loop promises.
					ibDataNode said;
					try {
						ibMcpSetProperty(property, one, said, why);
					}
					catch (const ibCoreException& e) {
						why = e.GetErrorDescription();
					}
				}

				if (why.IsEmpty())
					continue;

				auto entry = std::make_shared<ibDataNode>();
				entry->SetValue(ibT("property"), field.first);
				entry->SetValue(ibT("reason"), why);
				refused.push_back(ibDataValue::Child(entry));
			}

			if (!refused.empty())
				result.AddField(ibT("refused"), ibDataValue::Array(refused));
		}

		// ⚠ A FORM WITH NO KIND IS NOT FINISHED — and announced, it puts the studio's form wizard in front
		// of a person in the middle of a tool call (2026-09-28: `FormType: "Object form"`, a word no form
		// has, taken from this tool's own example). So it is refused here, before anything is told of it,
		// with the words its owner offers.
		if (ibValueMetaObjectForm* form = created->ConvertToType<ibValueMetaObjectForm>()) {
			if (form->GetTypeForm() == ibNOT_FOUND) {
				// ⚠ IN THE PROPERTY'S OWN WORDS — its ids and the labels it matches, in the studio's language. The
				// owner's names for the kinds were offered here, and the property refused them: `FormList` (2026-10-28).
				ibString words;
				ibPropertyChoiceList kinds;
				if (ibProperty* property = form->GetProperty(ibT("FormType")))
					property->GetValueList(kinds);
				for (unsigned int idx = 0; idx < kinds.GetCount(); idx++) {
					if (kinds.GetId(idx) == ibNOT_FOUND)
						continue;   // the kindless form, the one refused here
					words += (words.IsEmpty() ? ibString() : ibString(ibT(", "))) +
						ibString::Format(ibT("%lld (%s)"), static_cast<long long>(kinds.GetId(idx)), kinds.GetLabel(idx));
				}
				metaData->RemoveMetaObject(created, parent);
				refusal = ibString::Format(ibMcpText("A form is made with its kind - properties: {\"FormType\": ...}, "
					"by id or by word, one of: %s. Nothing was created."), words);
				return false;
			}
		}

		// ⚠ AND A TEMPLATE IS MADE WITH ITS KIND — the composer one when the word asked for it, a spreadsheet when nobody
		// said: announced with none, it would put the studio's template wizard in front of a person the way a form
		// would. Of the kinds the property offers (ibPropertyTemplate::GetValueList) and through the same door, so a
		// composer under a report is told to it (ibValueMetaObjectTemplate::OnPropertyChanged).
		if (ibProperty* templateData = created->GetProperty(ibT("TemplateData")); templateData != nullptr
			&& templateData->IsEmptyProperty()) {
			const long wanted = static_cast<long>(composerKind ? ibTemplateType::Composer : ibTemplateType::Spreadsheet);
			ibPropertyChoiceList kinds;
			templateData->GetValueList(kinds);
			ibString why = ibMcpText("not a kind the template offers");
			bool placed = false;
			for (unsigned int idx = 0; idx < kinds.GetCount() && !placed; idx++) {
				if (kinds.GetId(idx) == wanted)
					placed = ibMcpApplyByHand(templateData, kinds.GetValue(idx), why);
			}
			if (!placed) {
				metaData->RemoveMetaObject(created, parent);
				refusal = ibString::Format(ibMcpText("The template's kind was refused (%s). Nothing was created."), why);
				return false;
			}
		}

		// ⚠ AND THE STEP THAT STANDS BESIDE THE DIALOG. For a form, choosing the kind and BUILDING
		// the initial layout are two statements in the same branch of the click path: skipping the
		// ask skipped the build too, and the form came out standing in the tree with nothing inside
		// it — "the stored layout is missing", from a form created a second earlier.
		//
		// Asked of the OWNER, exactly as the click path does once the person has answered. The
		// answers were ours; the building is still the platform's.
		if (parent != nullptr) {

			if (ibValueMetaObjectGenericData* owner =
					parent->ConvertToType<ibValueMetaObjectGenericData>()) {
				if (ibValueMetaObjectFormBase* form =
						created->ConvertToType<ibValueMetaObjectFormBase>())
					owner->OnCreateFormObject(form);
			}

			// (A COMPOSER IS THE OTHER HALF OF THE SAME RULE — the FIRST composer is the report's default, and a
			//  report with no default opens as an EMPTY WINDOW with every check passing (2026-09-03). Its report
			//  is told by the composer itself when its kind is set, above: the same road the click takes.)
		}

		// The object was created under a generated name — CreateMetaObject guarantees one that does
		// not collide — and the name the caller asked for replaces it here, through the door that
		// checks the siblings and tells the studio's tree.
		const ibString name = ArgName().Text(params);
		if (!name.IsEmpty() && !metaData->RenameMetaObject(created, name)) {
			// The object stands; only the name did not take. Said out loud,
			// because a caller that asked for a name and got another one
			// would go looking for the wrong thing next.
			result.SetValue(ibT("nameRefused"), name);
		}

		// The rest of the header. Neither is a property, so neither can travel in the map.
		if (auto note = params.FindField(ArgNote().Name()))
			created->SetNoteContent(note->AsString());
		if (auto help = params.FindField(ArgHelp().Name()))
			created->SetHelpContent(help->AsString());

		// ⭐⭐ AND NOW IT IS RUN AND ANNOUNCED — the two phases the quiet road skips.
		//
		// THE QUIET ROAD IS CHOSEN ON PURPOSE: a create that carries its answers must not stop to
		// ASK, and the ordinary road ends in `Created`, which the studio's tree answers by putting
		// a FORM WIZARD in front of a person in the middle of a tool call (seen live, 2026-09-03).
		//
		// 🛑 ITS PRICE IS PAID HERE, IN FULL. Every hook that fires for a NEW object is skipped on
		// this road, so each one must be said again — and the moment one is missed the object stands
		// finished and wrong, with every check passing: a report whose composer is not the DEFAULT
		// one opens as an EMPTY WINDOW. That is what happened, and it is why these are written out
		// together instead of being remembered one at a time.
		// ⭐ AND UNCONDITIONALLY, because the quiet road is now the only road: `name` is required, so
		// the branch that used to weigh whether the caller had answered enough can no longer come
		// out false. What was a condition is a statement.
		if (!created->OnBeforeRunMetaObject(newObjectFlag)
			|| !created->OnAfterRunMetaObject(newObjectFlag)) {

			// It could not be brought to life — so it does not stand. Removed while it is still
			// reachable, which is the only moment it can be.
			metaData->RemoveMetaObject(created, parent);
			refusal = ibString::Format(ibMcpText("The %s was built but could not be started."), kind);
			return false;
		}

		// …AND ANNOUNCED, because only now is there a result to announce. Everything above is
		// part of ONE create: the properties, the name, the note, the run.
		metaData->MetaObjectStage(ibMetaDataNotifier::ibMetaStage::Created, created);

		// ⚠ AN OBJECT THAT EXISTS IS NEVER REPORTED AS A FAILURE.
		//
		// This used to answer with a refusal when the description could not be
		// built — and the object was standing in the tree the whole time. A
		// caller reading "error" does the one thing that makes it worse: it tries
		// again, and now there are two. That happened, and the second one could
		// not even take the name because the first had it.
		//
		// So the outcome is stated in parts: what was made, what it is called,
		// and whether it could be described. Only the last of those is allowed
		// to be false.
		result.AddField(ibT("created"), ibDataValue::Bool(true));
		ibMcpSayObject(created, result);

		// ⭐⭐ AND WHAT THIS APPLICATION ALREADY HAS BY NEARLY THAT NAME — said at the one moment it
		// can still change the caller's mind, and said whether or not it was asked for.
		//
		// 🛑 THE MISTAKE IT EXISTS TO PREVENT (measured over this wire, 2026-09-09): a separator
		// attribute called `Organization` was created and typed as a STRING while the application
		// already carried a catalog `Organisations`. Nothing refused it — a string is a perfectly
		// good type — and the result was a parallel vocabulary for something the model already had.
		// Only a person reading the tree caught it - Max, looking at the same application: you are
		// adding a catalog when the base already has one. A create that answers "made" and nothing
		// else cannot be told apart
		// from a create that was a good idea.
		//
		// ⭐ THE MATCH IS DELIBERATELY DUMB, because a clever one would be wrong quietly. A shared
		// PREFIX of five characters or one name inside the other — that is the whole rule, and it
		// spans the case that bit us (`Organization` / `Organisations` diverge at the sixth letter,
		// so no equality, substring or plural rule would have caught it). It over-answers rather than
		// under-answers: a neighbour that is not relevant costs a line to read, one that is missing
		// costs a parallel model.
		//
		// ⭐ AND IT SAYS WHERE THE NEIGHBOUR LIVES AND HOW TO POINT AT IT. The kind and the owner are
		// what turn "there is something similar" into a decision, and for a stored object the
		// reference spelling is the answer the caller most likely wanted in the first place.
		SayNeighbours(metaData, created, result);

		// ⭐ …AND HOW A THING BY THAT NAME IS USUALLY BUILT, from the corpus - before the first attribute is added.
		SayPatterns(created, result);

		// ⭐ AND WHAT IT WILL TAKE, asked of the object that now exists. This is the half that lets
		// the tool know nothing about any particular kind: a caller creates, reads back the whole
		// property list with the words each one accepts, and sets the rest — without this file, or
		// the caller, holding a list that a rename in the platform would quietly invalidate.
		ibMcpSayProperties(created, result, ibEmptyString, /*editableOnly*/ true);

		// ⭐ SAID AT THE MOMENT OF CREATION, not discovered at save time. A register
		// created now is not yet valid — some document has to record into it — and
		// the useful moment to learn that is while you are still building it.
		std::vector<ibDataValue> complaints;
		for (const ibString& complaint : Complaints(created))
			complaints.push_back(ibDataValue::String(complaint));

		if (!complaints.empty()) {
			result.AddField(ibT("incomplete"), ibDataValue::Array(complaints));
			result.SetValue(ibT("nextStep"),
				ibMcpText("The object exists but is not finished - the lines above are the platform's own "
				  "words about what it is still missing."));
		}

		// ⭐ THE CHECK IS KEPT AND THE DUMP IS NOT. Whether the new object can describe itself is a
		// real fact worth answering — an incomplete one cannot, and a caller needs to know that
		// before building on it. Its whole NODE was pasted in beside the answer as well, and that
		// was 7 KB of which the useful part was already above: `properties` lists every property
		// with what it holds, while the node repeats them and adds a base64 blob (Interface, Roles,
		// Composition) on every predefined attribute. Creating one catalogue answered with more
		// text than the map of the entire application, and the `id` had to be found by eye
		// (measured over MCP, 2026-09-03). metadata_get still hands the node over to anyone who
		// wants it.
		ibDataNode described;
		if (ibBuildMetaObjectNode(created, described)) {
			result.AddField(ibT("described"), ibDataValue::Bool(true));
		}
		else {
			result.AddField(ibT("described"), ibDataValue::Bool(false));
			result.SetValue(ibT("note"),
				ibMcpText("Created, but it cannot describe itself yet - usually because it is not "
				  "complete. Use the id above to fill it in."));
		}

		// ⭐⭐ THE SECOND ROAD TO THE RECORD, AND THE ONLY MOMENT IT IS FREE. The handshake asks every
		// client to write down WHY a thing exists — and a handshake is read once, at the start, by a
		// session that has nothing to write yet; several clients truncate it outright (measured
		// 2026-09-03: a live copy ended mid-sentence well before that paragraph). Here the reason is
		// in hand: somebody has just decided this object should exist and knows what was rejected.
		//
		// ⚠ ON CREATION ONLY. Said after every write it becomes noise, and noise is how a caller
		// learns to skip the answer's prose.
		result.SetValue(ibT("record"),
			ibMcpText("Why does it exist, and which shape was rejected? Write it on the object now - "
			  "note_write {id, target: \"notes\", text}. An application records what was built and "
			  "never why, so this is lost when your session ends."));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolMetadataCreate);

//---------------------------------------------------------------------------
// metadata_accepts
//---------------------------------------------------------------------------
//
// WHERE A THING CAN GO, asked instead of discovered by trying. Without this a
// caller learns the shape of the tree by attempting things and reading
// refusals — which works, and costs a round trip and a wrong step every time.
//
// ⭐ THE ANSWER IS THE PARENT'S OWN. Every kind the registry knows is offered to
// the object and it says yes or no (ResolveChild / FilterChild) — the same
// question the studio's Add menu is built from. No list here, so a metatype
// that becomes legal somewhere shows up here the day it does.
//
class ibMcpToolMetadataAccepts : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("metadata_accepts"); }

	// ⚠ ASKED THE WAY THE CALL WAS MADE. This said `checking what can go inside ''` for every
	// by-KIND call, because ibMcpNameOf resolves an `id` and there was none — the person watching
	// saw an empty quote where the subject should be. A line that names nothing is worse than no
	// line: it reads as the tool having lost track of what it was doing.
	ibString GetActivity(const ibDataNode& params) const override
	{
		const ibString kind = ArgAcceptsKind().Text(params);

		if (!kind.IsEmpty())
			return ibString::Format(ibMcpText("asking what a %s holds"), kind);

		const ibString named = ibMcpNameOf(params);
		return named.IsEmpty()
			? ibString(ibMcpText("checking what can go inside the application"))
			: ibString::Format(ibMcpText("checking what can go inside '%s'"), named);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("What can be added inside - attributes, tabular sections, dimensions, resources - "
			"with the properties it holds, and, for an existing object, what it is still missing "
			"to be valid. Ask it of a KIND before creating anything (an empty one is built, asked "
			"and dropped, so nothing is added to the application), or of an OBJECT by id. Ask "
			"this before building, instead of trying kinds until one is accepted.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgAcceptsId(), ArgAcceptsKind(), ArgParentId(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = ibMcpMetaDataNamed(params, refusal);
		if (metaData == nullptr)
			return false;

		// ⭐⭐ ASKED OF A KIND, BY MAKING ONE. To learn what a Catalog holds there used to be no way
		// but to create a real Catalog in the application and look at it — so a caller had to
		// commit before it could ask, and anything that wanted the answer in advance needed a table
		// of kinds written here, which is the hardcode this whole file has been shedding.
		//
		// A type can answer for itself: build ONE, unattached, ask it, drop it. Max, 2026-09-01:
		// *"you need a type — you create an empty one, write it into your stream, and you have the
		// list of what it accepts."*
		//
		// ⚠ UNATTACHED IS THE WHOLE TRICK. Parent is null, so it is created through the value
		// registry and never enters the application: no metaId is spent, no lifecycle event
		// fires, the tree is told nothing and there is nothing to undo. It is a question, not a
		// creation — which is why this does not go through ibMetaData::CreateMetaObject.
		const ibString askedKind = ArgAcceptsKind().Text(params);

		if (!askedKind.IsEmpty()) {

			const ibClassId clsid = ibResolveMetaKind(metaData, askedKind);
			if (clsid == 0) {
				refusal = ibString::Format(
					ibMcpText("'%s' is not a kind of metadata object in this application."), askedKind);
				return false;
			}

			// 🛑 A METAOBJECT CANNOT BE BORN WITHOUT A PARENT, whatever the code looks like.
			//
			// ibValueMetaObject::Init reads as though it could — `if (parent == nullptr) return
			// true;` is written there — and that line is UNREACHABLE: it is guarded by
			// `paParams[0]->ConvertToValue(parent)`, which returns true only when the pointer came
			// out non-null. The dead branch is what sent me to pass a null slot, which is
			// dereferenced a frame earlier and took the studio down (2026-09-01,
			// ibValue::IsReference). Reading a branch is not the same as reaching it.
			//
			// ⭐⭐ AND THAT IS THE SHAPE, NOT A LIMITATION. Max, 2026-09-01: *"you can only create
			// tree-wise — first the catalog, then you hang the attributes on it. The schema simply
			// does not let you drift."* A kind is asked WHERE IT WOULD LIVE, because that is the
			// only place the question has an answer: an attribute under a catalog holds different
			// things from one under a register.
			//
			// So the sample is born under the parent the caller names — the ROOT when they name
			// none, which is where the top-level kinds live — and taken straight back out. Nothing
			// else is told: this does not go through ibMetaData::CreateMetaObject, so no id is
			// minted, no lifecycle event fires and the tree hears nothing. RemoveChild destroys it
			// and the application is as it was.
			ibValueMetaObject* root = nullptr;

			if (ArgParentId().Given(params)) {
				root = ibFindMetaObjectById(metaData, ArgParentId().Whole(params));
				if (root == nullptr) {
					refusal = ibString::Format(ibMcpText("Nothing in this application has id %lld."),
						static_cast<long long>(ArgParentId().Whole(params)));
					return false;
				}
			}
			else {
				root = metaData->GetRootMetaObject();
			}

			if (root == nullptr) {
				refusal = ibMcpText("This application has no root to build against.");
				return false;
			}

			ibValue* under[] = { root };
			ibValuePtr<ibValueMetaObject> sample;

			try {
				sample = ibValue::CreateObject(clsid, under, 1);
			}
			catch (...) {
				sample = nullptr;
			}

			// ⭐ A REFUSAL THAT SAYS WHERE TO ASK INSTEAD. The root accepts the top-level kinds; an
			// ATTRIBUTE or a tabular section lives inside an object, and the root turns it down —
			// which is not a failure of this verb but the answer to a question asked in the wrong
			// place.
			if (sample == nullptr) {
				refusal = ibString::Format(
					ibMcpText("'%s' does not go inside '%s'. Metadata is built tree-wise - a catalog first, "
					  "then the attributes on it - so name the parent it would live under with "
					  "`parentId`, and this will answer for it there."),
					askedKind, root->GetName());
				return false;
			}

			// ⚠ AND IT NEEDS TO KNOW WHICH APPLICATION IT BELONGS TO — not to enter it, but to be
			// ASKED anything: ibValueMetaObject::IsEditable dereferences m_metaData without a guard,
			// and the property walk asks every property whether it can be edited. Told here, so the
			// sample can answer; it is still attached to nothing and still dropped below.
			sample->SetMetaData(metaData);

			result.SetValue(ibT("kind"), askedKind);
			ibMcpSayProperties(sample, result, ibEmptyString, /*editableOnly*/ true);

			// The same two lines the by-id path uses below: the registry is the list, the object
			// is the judge — and here the judge is one built for the question.
			std::vector<ibDataValue> accepts;
			for (const ibCtorAbstractType* ctor :
				ibValue::GetListCtorsByType(ibCtorObjectType::ibCtorObjectType_object_metadata)) {

				if (ctor != nullptr && sample->FilterChild(ctor->GetClassType()))
					accepts.push_back(ibDataValue::String(ctor->GetClassName()));
			}
			result.AddField(ibT("accepts"), ibDataValue::Array(accepts));

			// ⚠ TAKEN OUT THE WAY IT WENT IN. Init attached it to the root's OWNING child vector,
			// so the root is what destroys it — a wxDELETE here would free a node the vector still
			// holds. This is the same pairing ibMetaData::CreateMetaObject uses on a failed create.
			//
			// 🛑 AND THE OWNER MADE AGAIN WITHOUT IT. While the sample stood under a register, the
			// register rebuilt the record set the studio's compile cache keeps for it, the sample's
			// column among the rest (OnReloadMetaObject → InitializeObject). RemoveChild destroys the
			// sample and tells the owner nothing, so the column outlived its attribute: the next
			// sample's choice-link list walked that record set's columns and read freed memory
			// (2026-12-17, an Attribute then a Dimension asked under a calculation register took the
			// studio down). The owner reloads once more, and what it keeps stands as it does.
			root->RemoveChild(sample);
			root->OnReloadMetaObject();
			return true;
		}

		ibValueMetaObject* object = nullptr;
		if (auto id = params.FindField(ArgId().Name())) {
			if (id->Kind() == ibDataKind::Number) {
				object = ibFindMetaObjectById(metaData, id->AsInt());
				if (object == nullptr) {
					refusal = ibString::Format(ibMcpText("Nothing in this application has id %s."),
						id->AsNumber().ToString());
					return false;
				}
			}
		}

		if (object == nullptr)
			object = metaData->GetRootMetaObject();

		if (object == nullptr) {
			refusal = ibMcpText("This application has no root.");
			return false;
		}

		// Ask the object about every metatype there is. The registry is the list;
		// the object is the judge.
		std::vector<ibDataValue> accepts;
		for (const ibCtorAbstractType* ctor :
			ibValue::GetListCtorsByType(ibCtorObjectType::ibCtorObjectType_object_metadata)) {

			if (ctor == nullptr)
				continue;
			if (object->FilterChild(ctor->GetClassType()))
				accepts.push_back(ibDataValue::String(ctor->GetClassName()));
		}

		std::vector<ibDataValue> settable;
		for (unsigned int i = 0; i < object->GetPropertyCount(); i++) {
			if (const ibProperty* property = object->GetProperty(i))
				settable.push_back(ibDataValue::String(property->GetName()));
		}

		// ⭐ AND THE HANDLERS THE MODULE MAY IMPLEMENT, with the arguments they
		// are called with. These are DECLARED on the object (ibEvent carries its
		// own argument names), so this is the platform saying what it will call
		// and with what — not a list anyone maintains, and not something a
		// caller should have to learn by writing a procedure and seeing whether
		// it ever runs.
		// A MODULE'S STANDARD HANDLERS — the same list the studio shows in
		// "Procedures and functions" for an empty module, and it lives on the
		// MODULE, not on the object that owns it (which is why asking a document
		// answers nothing).
		//
		// With the arguments, which is the half that matters here: a handler
		// whose signature does not match is not called, and nothing complains —
		// it simply never runs.
		std::vector<ibDataValue> handlers;

		const ibValueMetaObjectModuleBase* module = nullptr;

		if (object->ConvertToValue(module)) {

			ibStandartProcedureList procedures;
			module->GetStandartProcedures(procedures);
			for (const ibStandartProcedure& procedure : procedures) {

				std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
				entry->SetValue(ibT("name"), procedure.m_name);

				ibString signature = procedure.m_name + ibT("(");
				const std::vector<ibString>& args = procedure.m_args;
				for (size_t a = 0; a < args.size(); a++) {
					if (a > 0) signature << ibT(", ");
					signature << args[a];
				}
				signature << ibT(")");

				entry->SetValue(ibT("signature"), signature);
				handlers.push_back(ibDataValue::Child(entry));
			}
		}

		if (!handlers.empty())
			result.AddField(ibT("handlers"), ibDataValue::Array(handlers));

		std::vector<ibDataValue> complaints;
		for (const ibString& complaint : Complaints(object))
			complaints.push_back(ibDataValue::String(complaint));

		result.SetValue(ibT("name"), object->GetName());
		result.AddField(ibT("accepts"), ibDataValue::Array(accepts));
		result.AddField(ibT("properties"), ibDataValue::Array(settable));
		if (!complaints.empty())
			result.AddField(ibT("incomplete"), ibDataValue::Array(complaints));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolMetadataAccepts);

//---------------------------------------------------------------------------
// metadata_delete
//---------------------------------------------------------------------------
//
// THE OTHER HALF OF CREATE, and it was missing — which is not a small gap. A
// caller that can only add has no way back from its own mistake, and a
// application that cannot be saved because of a half-built object left behind
// is an application nobody can work in until somebody clicks Delete by hand.
//
// It takes the SAME road the toolbar's Delete takes: announce it so whatever is
// showing the object stops showing it, then remove. Not a second remover — one
// verb, reachable from two places.
//
class ibMcpToolMetadataDelete : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("metadata_delete"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("deleting '%s'"), ibMcpNameOf(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Remove an object from the application, with everything under it - exactly "
			"as pressing Delete in the tree would. Use it to undo a mistake: a half-built "
			"object left behind will block the application from being saved at all.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = ibMcpMetaDataNamed(params, refusal);
		if (metaData == nullptr)
			return false;

		const ibAppMetaId asked(ArgId().Whole(params));
		if (!asked.IsOk()) {
			refusal = ibMcpText("Pass the object's NodeId.");
			return false;
		}

		ibValueMetaObject* object = ibFindMetaObjectById(metaData, asked);
		if (object == nullptr) {
			refusal = ibString::Format(
				ibMcpText("Nothing in this application has id %lld."), static_cast<long long>(asked));
			return false;
		}

		// SAID BEFORE IT IS TRUE, because afterwards there is nothing left to name.
		const ibString name = object->GetName();
		const ibAppMetaId id = object->GetAppMetaId();

		// AN APPLICATION IS NOT AN OBJECT, and deleting the root would take the
		// whole tree with it. There is no legitimate caller for that here.
		if (object->GetParent() == nullptr) {
			refusal = ibString::Format(
				ibMcpText("'%s' is the root of the application and cannot be removed."), name);
			return false;
		}

		metaData->RemoveMetaObject(object);
		metaData->Modify(true);

		result.AddField(ibT("deleted"), ibDataValue::Bool(true));
		result.SetValue(ibT("name"), name);
		result.SetValue(ibT("id"), id);
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolMetadataDelete);

//---------------------------------------------------------------------------
// metadata_move — the order of an object among its siblings
//---------------------------------------------------------------------------

class ibMcpToolMetadataMove : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("metadata_move"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("moving '%s'"), ibMcpNameOf(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Change the place of an object among its siblings of the same kind - the order of "
			"the sections in the navigation panel, of the forms under an object, of what the tree shows. "
			"`position` is its place in that list, from 0. Answers with `order`, the siblings of the same "
			"kind as they now stand. The order is part of what app_save keeps and app_apply hands to "
			"the running application.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId(), ArgPosition(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = ibMcpMetaDataNamed(params, refusal);
		if (metaData == nullptr)
			return false;

		const ibAppMetaId asked(ArgId().Whole(params));
		if (!asked.IsOk()) {
			refusal = ibMcpText("Pass the object's NodeId.");
			return false;
		}

		ibValueMetaObject* object = ibFindMetaObjectById(metaData, asked);
		if (object == nullptr) {
			refusal = ibString::Format(
				ibMcpText("Nothing in this application has id %lld."), static_cast<long long>(asked));
			return false;
		}

		ibValueMetaObject* const parent = object->GetParent();
		if (parent == nullptr) {
			refusal = ibString::Format(
				ibMcpText("'%s' is the root of the application and has no siblings."), object->GetName());
			return false;
		}

		// The objects of its kind — what `position` counts. The children of a parent are of every kind at
		// once; the object takes the place of the one standing at that position among its own.
		std::vector<ibValueMetaObject*> kind;
		for (unsigned int idx = 0; idx < parent->GetChildCount(); idx++) {
			ibValueMetaObject* child = parent->GetChild(idx);
			if (child->GetClassType() == object->GetClassType() && !child->IsDeleted())
				kind.push_back(child);
		}

		const std::int32_t position = (std::int32_t)ArgPosition().Whole(params);
		if (position < 0 || position >= (std::int32_t)kind.size()) {
			refusal = ibString::Format(
				ibMcpText("Position %i is past the objects of this kind - there are %i, counted from 0. "
					  "Nothing was moved."), (int)position, (int)kind.size());
			return false;
		}

		// The parent's door moves it, marks the application modified and announces `Moved` — or
		// refuses a read-only one, and nothing has moved.
		const unsigned int from = parent->GetChildPosition(object);
		if (!parent->ChangeChildPosition(object, parent->GetChildPosition(kind[position]))) {
			refusal = ibMcpText("The application refused the move - it is read-only. Nothing was moved.");
			return false;
		}

		result.SetValue(ibT("name"), object->GetName());
		result.SetValue(ibT("id"), object->GetAppMetaId());
		result.AddField(ibT("moved"), ibDataValue::Bool(parent->GetChildPosition(object) != from));

		// WHAT THE ORDER IS NOW, of the objects of the same kind - the answer to "did that put it where
		// I meant", without a second call to read the tree.
		std::vector<ibDataValue> order;
		for (unsigned int idx = 0; idx < parent->GetChildCount(); idx++) {
			const ibValueMetaObject* child = parent->GetChild(idx);
			if (child->GetClassType() == object->GetClassType() && !child->IsDeleted())
				order.push_back(ibDataValue::String(child->GetName()));
		}
		result.AddField(ibT("order"), ibDataValue::Array(order));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolMetadataMove);

//===========================================================================
// The WRITING half — folded in from mcpToolEdit.cpp on 2026-09-01.
//
// "Edit" named a moment in time, not a subject: the file held metadata verbs, a
// module verb and a document binding at once. The module verbs went to
// mcpToolModule.cpp, the binding was found to be a duplicate of metadata_bind, and
// what remains is metadata — which is this file.
//===========================================================================

//---------------------------------------------------------------------------
// metadata_set
//---------------------------------------------------------------------------
class ibMcpToolMetadataSet : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("metadata_set"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		// ⚠ A PROPERTY'S VALUE IS NOT ALWAYS A STRING — a boolean, a number and a metaobject all
		// arrive here, and reading one as a string RAISES (ibDataValue::Expect). This line is
		// decoration; the raise used to escape and take the whole answer with it, leaving a caller
		// with HTTP 500 over a change that had already landed.
		ibString shown;

		if (auto value = params.FindField(ibMcpValueArgument().Name())) {
			switch (value->Kind()) {
				case ibDataKind::String: shown = value->AsString(); break;
				case ibDataKind::Bool:   shown = value->AsBool() ? ibT("yes") : ibT("no"); break;
				case ibDataKind::Number: shown = value->AsNumber().ToString(); break;
				default: break;
			}
		}

		return ibString::Format(ibMcpText("setting %s of '%s' to '%s'"),
			ArgProperty().Text(params),
			ibMcpNameOf(params),
			shown);
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Set one property of a metadata object - a synonym, a comment, a switch, a word "
			"from a closed set, a relationship by name. Read the object with metadata_get first: "
			"the answer shows every property by name and what it currently holds, and a value "
			"you send back has the shape you saw there.\n"
			"A TYPE IS THE ONE THIS DOES NOT DO: an attribute's, a dimension's or a resource's "
			"type is a description rather than a value, and metadata_set_type is the verb for it "
			"(in words - String with a length, Number with precision and scale, CatalogRef.Goods).\n"
			"AND A RELATIONSHIP IS THE OTHER: which registers a document writes its movements to, "
			"which catalog owns another, what may be entered on the basis of what. Those hold "
			"METAOBJECTS and several of them at once, so they are set with metadata_bind - which "
			"ADDS to the set rather than replacing it, and tells the other end.");
	}

	// ⭐ TWO OF THESE BELONG TO THE DOOR, NOT TO THIS TOOL. `id` is read by
	// ibMcpObjectNamed and `value` by ibMcpSetProperty — both in mcpTool.cpp — so this file
	// used to declare, in its own words, names it does not read and cannot check. Now it says WHICH
	// arguments it takes and the door says what each is called and means, so the spelling, the
	// wording and the ORDER are one thing everywhere instead of one copy per tool.
	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {
			ibMcpIdArgument(), ArgProperty(), ibMcpValueArgument(), ibMcpLanguageArgument(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = ibMcpMetaDataNamed(params, refusal);
		if (metaData == nullptr)
			return false;

		ibValueMetaObject* object = ibMcpObjectNamed(params, refusal);
		if (object == nullptr)
			return false;

		const ibString name = ArgProperty().Text(params);
		if (name.IsEmpty()) {
			refusal = ibMcpText("No property named.");
			return false;
		}

		// ⚠ A NAME IS NOT AN ORDINARY PROPERTY. Writing it straight through the
		// property would walk past the check that keeps two siblings from
		// sharing one — an application where that happens is broken in a way
		// nothing downstream expects. So the same question the studio asks on
		// a rename is asked here, whichever door the name comes through.
		if (name.IsSameAs(ibT("Name"), false)) {

			const ibString wanted = ibMcpValueArgument().Text(params);
			if (wanted.IsEmpty()) {
				refusal = ibMcpText("A name cannot be empty.");
				return false;
			}

			if (!metaData->RenameMetaObject(object, wanted)) {
				refusal = ibString::Format(
					ibMcpText("Another object of this kind is already called '%s'."), wanted);
				return false;
			}

			result.SetValue(ibT("property"), name);
			result.SetValue(ibT("value"), object->GetName());
			return true;
		}

		ibProperty* property = object->GetProperty(name);

		// A CODE'S OR A DESCRIPTION'S FULL-TEXT FLAG is the owner's, in the field's node beside its type
		// (ibMcpMetadata::PredefinedFullTextHolder): written there through the owner's property, as the inspector does.
		ibValueMetaObject* owner = nullptr;
		if (property == nullptr && name.IsSameAs(ibT("FullTextSearch"), false)) {
			if (ibProperty* const holder = ibMcpMetadata::PredefinedFullTextHolder(object, &owner)) {
				const auto value = params.FindField(ibMcpValueArgument().Name());
				if (!value || value->Kind() != ibDataKind::Bool) {
					refusal = ibString::Format(ibMcpText("'%s' FullTextSearch is true or false."), object->GetName());
					return false;
				}
				auto node = std::make_shared<ibDataNode>(*holder->GetNodeValue().AsChild());
				node->SetField(ibProtocol::ibSchema::ibProperties::FullTextSearch, ibDataValue::Bool(value->AsBool()));   // SetValue adds a second field
				if (!ibPropertyGate::SetValue(owner, holder, ibDataValue::Child(node), &refusal))
					return false;
				metaData->Modify(true);
				bool now = false;
				holder->GetNodeValue().AsChild()->GetValue(ibProtocol::ibSchema::ibProperties::FullTextSearch, now);
				result.SetValue(ibT("property"), name);
				result.SetValue(ibT("value"), now);
				return true;
			}
		}

		if (property == nullptr) {
			refusal = ibString::Format(
				ibMcpText("'%s' has no property called '%s'. metadata_get lists the ones it has."),
				object->GetName(), name);
			return false;
		}

		// 🛑⭐⭐ A PROPERTY WHOSE VALUE IS A SET IS REFUSED HERE, AND IT USED TO GO THROUGH — BY
		// REPLACEMENT. This tool's own description has said for weeks that relationships belong to
		// metadata_bind "because they hold METAOBJECTS and several of them at once"; nothing
		// enforced it. So the VALUE was checked — a name outside the candidate list was refused,
		// naming the list — while the VERB was not, and one accepted name replaced the whole set.
		//
		// MEASURED 2026-09-07: `metadata_set {GoodsIssue, ListRegisterRecord, "Settlements"}` was
		// accepted, and it unbound the document from the warehouse register it had always written.
		// The next posting died on `RegisterRecords.GoodsInWarehouses` — a line nobody had touched,
		// in a module nobody had edited. A refusal that names the right verb costs one call; this
		// cost a broken document and the hour it takes to suspect a binding.
		//
		// ⭐ THE PROPERTY IS ASKED, NOT THE VALUE. `Mult` is its own answer to "how many of these at
		// once" (propertyObject.h), and it is the whole test — no cast, no reaching into what the
		// variant holds. A property that starts answering Mult tomorrow is covered the same day.
		ibPropertyChoiceList offered;
		if (property->GetValueList(offered) == ibPropertyChoiceMode::Mult) {
			refusal = ibString::Format(
				ibMcpText("'%s' holds SEVERAL AT ONCE - its value is the set, not one member - so "
					  "setting it here would replace everything in it with the one thing named. "
					  "Use metadata_bind {id: %lld, property: \"%s\", target: \"...\"}, which ADDS to "
					  "the set and tells the other end of the relationship; pass `remove` to take "
					  "one out, or `only` when replacing the set really is what you mean. Called "
					  "without a target it reads back what is bound."),
				name, static_cast<long long>(object->GetAppMetaId()), name);
			return false;
		}

		// ⭐⭐ THROUGH THE ONE DOOR, not through a copy of it. `ibMcpSetProperty` (mcpTool.cpp) is
		// where a value is placed on a property: the word of a closed set, the cell of ONE language
		// of a caption, the shape a composite takes, and the refusals that name what was wrong.
		//
		// 🛑 THIS TOOL CARRIED ITS OWN COPY of that path, and the two had already parted company.
		// The copy answered `'%s' would not take that value.` where the door says what shape it
		// holds and, for a type, which verb sets one. Worse, this tool DECLARES the `language`
		// argument and its copy never read it: writing one language of a Synonym through here
		// folded every other language away, silently, which is the exact loss the door's language
		// branch exists to prevent (measured over MCP, 2026-09-03).
		//
		// What stays here is what belongs to this tool rather than to the placing: the rename gate
		// above, the "no such property" sentence that names metadata_get, marking the application
		// modified, and the object's own complaints.
		if (!ibMcpSetProperty(property, params, result, refusal, object->GetName()))
			return false;

		metaData->Modify(true);

		ibMcpReportComplaints(result, object);
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolMetadataSet);

//---------------------------------------------------------------------------
// metadata_set_type
//---------------------------------------------------------------------------
//
// WHY A VERB OF ITS OWN, when metadata_set exists.
//
// A type is the commonest edit there is — an attribute without one stores
// nothing — and it is the one property whose value is a STRUCTURE. Sending that
// structure back through the JSON view does not work and cannot be made to:
// the reader takes the type list from the node's PROPERTY area, while a JSON
// array comes back in the FIELD area, because the view flattens the two on the
// way out and guesses on the way in (serialize/provider/jsonProvider.h says so plainly).
// The value went in, nothing landed, and no error was raised.
//
// So the shape stops being the caller's problem: it says "String, 20" and this
// builds the description. Which is a better door anyway — asking a caller to
// reproduce an engine's internal node was never good design, only convenient
// for me.
//
class ibMcpToolMetadataSetType : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("metadata_set_type"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("giving '%s' the type %s"),
			ibMcpNameOf(params),
			ArgType().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Give an attribute, a dimension or a resource its type - in words: String with a "
			"length (0 - no limit) and an allowed length, Number with precision, scale and its sign, Date with what it "
			"holds, Boolean, or a reference such as CatalogRef.Goods. type_list shows what names exist.\n"
			"A catalog's or a chart's Code and Description and a document's Number take a String or a Number too - by "
			"their own id, which metadata_get gives under the owner's property of that name, beside the type it holds.\n"
			"WHICH REFERENCE, by what the field MEANS - a reference field may be as narrow or as wide as that:\n"
			"* ONE KIND OF THING (the customer, the warehouse) - that object's own reference, CatalogRef.Counterparties. "
			"The default: a choice opens its list, a query joins its one table, anything else is refused.\n"
			"* A FEW KINDS KNOWN NOW AND MEANT TO STAY CLOSED (a customer or a supplier) - a composite of those "
			"references, through `description`. A catalog added later does not join it, which is the point.\n"
			"* AN ITEM OF ANY OBJECT OF A METATYPE, those added later included (a basis, an analytics value, what a "
			"note is attached to) - the family: CatalogRef, DocumentRef, ChartOfAccountsRef. Stored as a reference; "
			"a document put into a CatalogRef leaves it empty.\n"
			"* ANYTHING THAT CAN BE REFERRED TO (the object a change history is kept for, a file attached to any "
			"object, a journal's subject) - AnyRef.\n"
			"* A CHART OF CHARACTERISTIC TYPES' `TypesOfCharacteristics` - what its characteristics, and the account "
			"analytics typed by them, may hold - is where the wide ones belong most: an analytics kind that takes "
			"any catalog's item is CatalogRef there, and the chart stays open to catalogs added later.\n"
			"The wider the type, the less a query and a form know: a family is read across every table of its kind, "
			"through the dot only what all of them have, and a choice has to ask which list to open "
			"(choice_preview takes it as `list`). So do not widen a field to avoid choosing; and where it MEANS any of "
			"them, do not list every type there is today either - that list is the field nobody extends when the next "
			"catalog arrives.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId(), ArgType(), ArgTypeShape(), ArgLength(), ArgPrecision(), ArgScale(),
			ArgAllowedLength(), ArgNonNegative(), ArgDateFraction(), ArgTypeId(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = ibMcpMetaDataNamed(params, refusal);
		if (metaData == nullptr)
			return false;

		ibValueMetaObject* object = ibMcpObjectNamed(params, refusal);
		if (object == nullptr)
			return false;

		// ⭐ FIND THE TYPE PROPERTY, DO NOT NAME IT. Most objects call it "Type",
		// but a Command calls its own "ParameterType" — and the hard-coded name
		// answered "'PrintForm' has no type to set" about an object that plainly
		// has one, which is a refusal that teaches the caller something false.
		//
		// So the name is tried first (it is right nearly always and costs one
		// lookup), and otherwise the object is ASKED: a type property is one that
		// HOLDS A TYPE DESCRIPTION, and an object almost always has exactly one.
		// Two would be a real ambiguity, so that case is refused BY NAME rather
		// than guessed — the caller can then say which.
		//
		// ⭐ THE QUESTION GOES TO THE VALUE, NOT TO THE PROPERTY'S CLASS. It used to
		// `dynamic_cast<ibPropertyType*>` — three times, one of them inside a loop over every
		// property of the object, so the search for "which one is about a type" was a search for a
		// class name. What is actually being looked for is a value that hides an ibTypeDescription,
		// and that is what the variant IS. Same move as the relationship above: the description
		// lives in the value, so the value answers.
		// `find_`, not `get_`: this walks every property of the object asking "are you the type
		// one", and all but one answer no. The raising form is for a shape already known.
		auto typeValueOf = [](ibProperty* candidate) -> ibVariantAttribute* {
			return candidate != nullptr ? candidate->find_cell_variant<ibVariantAttribute>() : nullptr;
		};

		ibProperty*              typeProperty = object->GetProperty(ibT("Type"));
		ibVariantAttribute*  typeValue    = typeValueOf(typeProperty);

		if (typeValue == nullptr) {

			typeProperty = nullptr;
			std::vector<ibString> found;

			for (unsigned int idx = 0; idx < object->GetPropertyCount(); idx++) {
				ibProperty* candidate = object->GetProperty(idx);
				if (ibVariantAttribute* carried = typeValueOf(candidate)) {
					typeProperty = candidate;
					typeValue    = carried;
					found.push_back(candidate->GetName());
				}
			}

			if (found.size() > 1) {
				ibString names;
				for (const ibString& name : found)
					names << (names.IsEmpty() ? ibT("") : ibT(", ")) << name;
				refusal = ibString::Format(
					ibMcpText("'%s' has more than one type to set (%s). Say which with metadata_set."),
					object->GetName(), names);
				return false;
			}
		}

		// ⭐ …OR THE ONE ITS OWNER SHOWS IT BY. A code, a description, a number have no type property of their own: the
		// holder on the owner, under the attribute's name, shows the type and takes it in the attribute's node, as the
		// inspector sends it (ibPropertyPredefinedType, #646). Asked of its value: a holder whose node carries no type takes none.
		ibValueMetaObject* const owner = object->GetParent();
		ibProperty* const holder = typeValue == nullptr && owner != nullptr ? owner->GetProperty(object->GetName()) : nullptr;
		ibTypeDescription heldType;
		const bool held = holder != nullptr && holder->GetNodeValue().Kind() == ibDataKind::Child
			&& ibTypeDescriptionMemory::ReadNode(holder->GetNodeValue(), heldType) && heldType.GetClsidCount() > 0;

		if (typeValue == nullptr && !held) {
			refusal = ibString::Format(
				ibMcpText("'%s' has no type to set."), object->GetName());
			return false;
		}

		// PLACED WHERE THE TYPE LIVES - its own property, or the holder, the attribute's node around it - and read back from
		// there.
		const auto place = [&](const ibTypeDescription& type) -> bool {
			if (typeValue != nullptr) {
				typeValue->SetFromTypeDesc(type);
				return ibMcpApplyByHand(typeProperty, ibVariant(new ibVariantAttribute(*typeValue)), refusal);
			}
			ibDataValue fields;
			ibTypeDescriptionMemory::WriteNode(fields, type);
			auto node = std::make_shared<ibDataNode>(*holder->GetNodeValue().AsChild());
			for (const auto& field : fields.AsChild()->Fields())
				node->SetField(field.first, field.second);
			return ibPropertyGate::SetValue(owner, holder, ibDataValue::Child(node), &refusal);
		};
		const auto placed = [&]() -> ibTypeDescription {
			if (typeValue != nullptr)
				return typeProperty->get_cell_variant<ibVariantAttribute>()->GetTypeDesc();
			ibTypeDescription now;
			ibTypeDescriptionMemory::ReadNode(holder->GetNodeValue(), now);
			return now;
		};

		// 🛑 A LENGTH OR A PRECISION THE FIELD CANNOT HOLD IS REFUSED, NOT CUT (#646): 70000 was placed as 4464, 300 digits
		// as 44. The bound is the studio's own (advpropType) - two doors, one answer - and it is asked of both roads here,
		// a name with its qualifiers and a whole description: the description placed 5000 characters and 36 digits that
		// `length` and `precision` refused (2026-11-05).
		const auto fits = [&refusal](bool string, bool number, std::int32_t length, std::int32_t precision, std::int32_t scale) {
			if (string && (length < 0 || length > MAX_LENGTH_STRING)) {
				refusal = ibString::Format(ibMcpText("A string's length is from 0 (no limit) to %d, not %d."),
					MAX_LENGTH_STRING, length);
				return false;
			}
			if (number && (precision < 0 || precision > MAX_PRECISION_NUMBER)) {
				refusal = ibString::Format(ibMcpText("A number's precision is from 0 (no limit) to %d, not %d."),
					MAX_PRECISION_NUMBER, precision);
				return false;
			}
			if (number && (scale < 0 || (precision > 0 && scale > precision))) {
				refusal = ibString::Format(ibMcpText("A number's scale is from 0 to its precision (%d), not %d."),
					precision, scale);
				return false;
			}
			return true;
		};

		const ibString typeName = ArgType().Text(params);

		// A NAME RESOLVES TWO WAYS, and the application's own goes first: a
		// reference type ("CatalogRef.Goods") exists only against the tree that
		// declared it, while a primitive is registered process-wide.
		// ⭐ AN ID IS ACCEPTED TOO, AND IT IS THE STABLE HALF. A name like
		// "CatalogRef.Goods" carries the OBJECT'S NAME inside it, so a rename
		// breaks every stored reference to it — silently, because the string
		// still looks like a type. The class id does not move: for a reference
		// type it is constructive, its body being the identity of what it points
		// at. So a caller that already has the id (type_list gives it) should
		// use it, and a name stays the convenient way to say it once.
		// ⭐ THE WHOLE DESCRIPTION IS ANSWERED FIRST, and before a type NAME is resolved — because a
		// caller sending one has said everything, and demanding a name beside it would refuse the
		// composite case this road exists for.
		if (auto shape = params.FindChild(ArgTypeShape().Name())) {

			ibTypeDescription described;
			const std::shared_ptr<ibDataNode> copy = std::make_shared<ibDataNode>(*shape);

			// ⭐ A TYPE IN THE LIST MAY BE SAID BY ITS NAME — `"Types": ["Number"]` — the way `type` says one.
			// The reader takes only the objects metadata_get writes, and a bare name reached it as a value of
			// the wrong kind: the call died inside with "ibDataValue: wrong value kind (expected 6, got 4)",
			// which tells the caller nothing (2026-09-17). A name is resolved here the two ways `type` resolves
			// one, and anything else in the list is refused in words.
			if (auto types = copy->FindField(ibT("Types")); types && types->Kind() == ibDataKind::Array) {
				std::vector<ibDataValue> entries;
				for (const ibDataValue& item : types->AsArray()) {
					// …and AN OBJECT WITHOUT ITS ID is named by its TypeDesc, the name metadata_get writes beside the id.
					// The reader takes the id alone and passed such an entry over without a word: a chart's
					// TypesOfCharacteristics given {"TypeDesc": "CatalogRef.Counterparties"} came back String, the call
					// answered as done, and the apply then refused every characteristic for a type the chart could not
					// hold (2026-11-14, an application built by script, measured)
					ibDataValue said = item;
					if (item.Kind() == ibDataKind::Child) {
						const std::optional<ibDataNode> object = item.AsChild();
						if (object && object->FindField(ibT("TypeId"))) {
							entries.push_back(item);
							continue;
						}
						const std::optional<ibDataValue> named = object ? object->FindField(ibT("TypeDesc")) : std::nullopt;
						if (!named) {
							refusal = ibMcpText("An entry of Types names its type - by TypeId, or by TypeDesc as metadata_get "
								"writes it.");
							return false;
						}
						said = *named;
					}
					if (said.Kind() != ibDataKind::String) {
						refusal = ibMcpText("Each entry of Types is a type's name (\"Number\", \"CatalogRef.Goods\") or the object "
							"metadata_get gives for one.");
						return false;
					}
					const ibString name = said.AsString();
					const ibCtorAbstractType* const ctor = metaData->GetAvailableCtor(name);
					const ibClassId named = ctor != nullptr ? ctor->GetClassType() : 0;
					if (named == 0) {
						refusal = ibString::Format(
							ibMcpText("'%s' in Types is not a type this application knows. type_list shows the names."), name);
						return false;
					}
					const std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
					entry->AddField(ibT("TypeId"), ibDataValue::String(ibString::Format(ibT("%llu"), static_cast<unsigned long long>(named))));
					entries.push_back(ibDataValue::Child(entry));
				}
				copy->SetField(ibT("Types"), ibDataValue::Array(entries));
			}
			ibDataValue carried = ibDataValue::Child(copy);

			bool readable = false;
			try { readable = ibTypeDescriptionMemory::ReadNode(carried, described); }
			catch (...) { readable = false; }   // a value of the wrong kind anywhere in the shape — refused below, in words
			if (!readable) {
				refusal = ibMcpText("That is not a type description this platform can read. Send back the "
					"shape metadata_get gives, with your changes in it.");
				return false;
			}
			if (!fits(described.ContainType(ibValueTypes::TYPE_STRING), described.ContainType(ibValueTypes::TYPE_NUMBER),
			          described.GetLength(), described.GetPrecision(), described.GetScale()))
				return false;

			if (!place(described))
				return false;

			metaData->Modify(true);

			ibDataValue written;
			if (!ibTypeDescriptionMemory::WriteNode(written, placed())) {
				refusal = ibMcpText("The description was placed, but could not be read back to confirm it.");
				return false;
			}

			result.AddField(ibT("type"), written);
			ibMcpReportComplaints(result, object->GetParent());
			return true;
		}

		ibClassId clsid = 0;
		if (auto typeId = params.FindField(ArgTypeId().Name())) {
			if (typeId->Kind() == ibDataKind::Number)
				clsid = (ibClassId)typeId->AsUInt();
		}

		if (clsid == 0) {
			if (const ibCtorAbstractType* const named = metaData->GetAvailableCtor(typeName))
				clsid = named->GetClassType();
		}

		if (clsid == 0) {
			refusal = ibString::Format(
				ibMcpText("'%s' is not a type this application knows. type_list shows the names."),
				typeName);
			return false;
		}

		// ⭐⭐ AND A TYPE THIS FIELD MAY NOT HOLD IS REFUSED — by the SAME rule the studio's type
		// picker offers by (ibBackendTypeApplicationFactory::GetTypesByFilter). A field says what KIND of
		// slot it is (a resource takes numbers, a boolean flag takes a flag, a reference field takes
		// references and primitives), and the picker has always thrown the rest out while building its
		// list.
		//
		// 🛑 THIS DOOR DID NOT ASK, because the rule lived inside that dialog and nothing here could
		// reach it. So `TypeDescription` — which belongs to exactly one place in the platform, a chart
		// of characteristic types' own Type — could be set on an ordinary attribute over MCP, making a
		// application the editor cannot produce and does not mean to have (Max, 2026-09-23: "it is
		// the wrong type, you cannot put it here at all — the question is how you got here").
		//
		// The rule moved to the backend for this: two doors, one answer.
		//
		// The KIND of slot is the field's own answer — every attribute, dimension and resource is an
		// ibBackendTypeApplicationFactory. Something that is not one cannot be asked, and is not refused for
		// failing to answer a question it was never given.
		const ibBackendTypeApplicationFactory* field = dynamic_cast<const ibBackendTypeApplicationFactory*>(object);
		std::vector<ibClassId> allowed;
		if (field != nullptr)
			ibBackendTypeApplicationFactory::GetTypesByFilter(field->GetFilterDataType(), metaData, allowed);
		if (!allowed.empty() && std::find(allowed.begin(), allowed.end(), clsid) == allowed.end()) {
			ibString offered;
			for (const ibClassId& may : allowed) {
				const ibString name = metaData->GetNameObjectFromId(may);
				if (!name.IsEmpty())
					offered << (offered.IsEmpty() ? ibT("") : ibT(", ")) << name;
			}
			refusal = ibString::Format(
				ibMcpText("'%s' cannot hold a '%s'. It takes: %s."),
				object->GetName(), typeName, offered);
			return false;
		}


		std::int32_t length = 10, precision = 10, scale = 0;
		params.GetValue(ibT("length"), length);
		params.GetValue(ibT("precision"), precision);
		params.GetValue(ibT("scale"), scale);

		ibTypeDescription description;
		description.SetDefaultMetaType(clsid);

		// The qualifiers only mean something for the type they belong to; set
		// unconditionally they would silently rewrite a neighbour's. Asked before they are cast (`fits`).
		//
		// ⭐ …AND WHAT THE CALL DOES NOT SAY, THE FIELD KEEPS. SetString / SetNumber default their trailing qualifier,
		// so a code made 30 long came back Variable and a non-negative sum took a sign again, without a word (Max,
		// 2026-11-10). The field's type as it stands answers for an allowed length, a sign, a fraction not given.
		const ibTypeDescription was = placed();
		if (typeName.IsSameAs(ibT("String"), false)) {
			if (!fits(true, false, length, precision, scale))
				return false;
			const ibAllowedLength allowed = length == 0 ? ibAllowedLength::ibAllowedLength_Variable
				: !ArgAllowedLength().Given(params) ? was.GetAllowedLength()
				: ArgAllowedLength().Text(params).IsSameAs(ibT("Fixed"), false) ? ibAllowedLength::ibAllowedLength_Fixed
				: ibAllowedLength::ibAllowedLength_Variable;
			description.SetString(static_cast<unsigned short>(length), allowed);
		}
		else if (typeName.IsSameAs(ibT("Number"), false)) {
			if (!fits(false, true, length, precision, scale))
				return false;
			description.SetNumber(static_cast<unsigned char>(precision), static_cast<unsigned char>(scale),
				ArgNonNegative().Given(params) ? ArgNonNegative().Flag(params) : was.IsNonNegative());
		}
		else if (typeName.IsSameAs(ibT("Date"), false)) {
			const ibString fraction = ArgDateFraction().Text(params);
			description.SetDate(!ArgDateFraction().Given(params) ? was.GetDateFraction()
				: fraction.IsSameAs(ibT("Date"), false) ? ibDateFractions::ibDateFractions_Date
				: fraction.IsSameAs(ibT("Time"), false) ? ibDateFractions::ibDateFractions_Time
				: ibDateFractions::ibDateFractions_DateTime);
		}

		// ⭐ WRITTEN THROUGH THE VALUE, and then the value is placed — the inspector's own sequence,
		// so whatever watches a property change sees this one. The variant is CLONED because the one
		// read out is the property's live data: mutating it and handing it back as "the new value"
		// is a write nobody was told about.
		if (!place(description))
			return false;

		metaData->Modify(true);

		// 🛑 READ BACK THROUGH THE PROPERTY, NOT THROUGH THE HANDLE WE WROTE WITH. `typeValue` is the
		// variant data as it was BEFORE the write; ApplyByHand placed a CLONE of it, so the property
		// now holds a different object and the local one is stale. Reading it reported
		// `length 56797, precision 221` for a reference type whose stored qualifiers are 10 / 10 / 0
		// — a plausible-looking answer that was simply somebody else's memory.
		//
		// ⭐ The point of reading back at all is to say what the property HOLDS rather than what was
		// asked for, and that is only true if the property is the thing asked.
		// ⭐⭐ AND SAID BY THE DESCRIPTION ITSELF. ibTypeDescriptionMemory::WriteNode is how a type is
		// written to a FILE — every type it holds, by NAME, with the qualifiers that belong to each
		// — and it is the reading that stays in step, because it is the one the format depends on.
		//
		// 🛑 THREE FIELDS CHOSEN BY EYE were what stood here: length, precision, scale. They are the
		// qualifiers of the two PRIMITIVE types and say nothing about the case this verb exists for
		// — a COMPOSITE type, several types at once — which came back reported as a length of 10.
		// The same shape the answer now carries is the shape metadata_set takes back, so a caller
		// can read a type and place it somewhere else without translating anything.
		const ibTypeDescription now = placed();

		// ⚠ ASKED WHETHER IT COULD SAY ITSELF. The family answers that, and a dropped answer here
		// would report a type that was never written as an empty one.
		ibDataValue described;
		if (!ibTypeDescriptionMemory::WriteNode(described, now)) {
			refusal = ibString::Format(
				ibMcpText("'%s' was set, but the type could not be read back to confirm it."),
				object->GetName());
			return false;
		}
		result.AddField(ibT("type"), described);

		// …and whether the OWNER is content now. A type set on an attribute can
		// leave the object it belongs to still unstorable, and that is knowable
		// here rather than at the next save.
		ibMcpReportComplaints(result, object->GetParent());
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolMetadataSetType);

namespace {

// ONE ENTRY OF A LIST A PROPERTY ANSWERED, BY NAME — its id as the list holds it (the application's metaId, or a number
// inside an object), or 0; `offered` gets every name the list has.
// The verbs below name the parts of what they set this way, each part out of the property's own list.
std::int64_t Named(const ibPropertyChoiceList& list, const ibString& asked, ibString& offered)
{
	std::int64_t found = 0;
	for (unsigned int idx = 0; idx < list.GetCount(); idx++) {
		offered << (offered.IsEmpty() ? ibT("") : ibT(", ")) << list.GetName(idx);
		if (list.GetName(idx).IsSameAs(asked, false))
			found = list.GetId(idx);
	}
	return found;
}

} // namespace

//---------------------------------------------------------------------------
// metadata_set_schedule
//---------------------------------------------------------------------------

// ⭐ A CALCULATION REGISTER'S SCHEDULE, SET IN WORDS — the verb for an ibCalcScheduleDescription, as metadata_set_type
// is the verb for a type description: one value made of parts (the schedule register, its value resource, its date
// dimension, the links), each named, each checked against what that register actually has, and placed as one.
class ibMcpToolMetadataSetSchedule : public ibMcpTool {

	static const ibArg& ArgScheduleRegister() {
		static const ibArg a(ibT("register"), ibArg::Kind::Text,
			ibMcpText("The information register holding the schedule, by name. An empty string takes the schedule off. "
				"Omitted, nothing changes and the schedule is read back."));
		return a;
	}
	static const ibArg& ArgScheduleValue() {
		static const ibArg a(ibT("value"), ibArg::Kind::Text,
			ibMcpText("The schedule register's resource that is the schedule's value (hours, days) - a resource holding a number."));
		return a;
	}
	static const ibArg& ArgScheduleDate() {
		static const ibArg a(ibT("date"), ibArg::Kind::Text,
			ibMcpText("The schedule register's dimension that is the schedule's date - a dimension holding a date."));
		return a;
	}
	static const ibArg& ArgScheduleLinks() {
		static const ibArg a(ibT("links"), ibArg::Kind::Node,
			ibMcpText("How a record finds its schedule rows: {\"<schedule dimension>\": \"<field of the calculation register>\"} - "
				"a dimension of the calculation register whose type meets the schedule dimension's. Every dimension of the schedule but its date "
				"is linked: a schedule with a link left out is refused when the application is saved."));
		return a;
	}

	// The schedule as names, for the answer: each part by its application's metaId.
	static void Say(const ibMetaData* metaData, const ibValueMetaObject* object, const ibCalcScheduleDescription& scheduleDesc, ibDataNode& result)
	{
		const ibValueMetaObjectRegisterData* schedule = scheduleDesc.IsOk()
			? metaData->FindAnyObjectByFilter<ibValueMetaObjectRegisterData>(scheduleDesc.GetRegister()) : nullptr;
		const ibValueMetaObjectRegisterData* calculation = dynamic_cast<const ibValueMetaObjectRegisterData*>(object);
		const auto nameIn = [](const ibValueMetaObjectRegisterData* owner, const ibAppMetaId& id) -> ibString {
			const ibValueMetaObjectAttributeBase* field = owner != nullptr && id.IsOk() ? owner->FindAnyAttributeObjectByFilter(id) : nullptr;
			return field != nullptr ? field->GetName() : ibString();
		};
		result.SetValue(ibT("register"), schedule != nullptr ? schedule->GetName() : ibString());
		result.SetValue(ibT("value"), nameIn(schedule, scheduleDesc.GetValue()));
		result.SetValue(ibT("date"), nameIn(schedule, scheduleDesc.GetDate()));
		auto links = std::make_shared<ibDataNode>();
		for (const ibCalcScheduleLink& link : scheduleDesc.GetLinks())
			links->SetValue(nameIn(schedule, link.m_dimension), nameIn(calculation, link.m_field));
		result.AddField(ibT("links"), ibDataValue::Child(links));
	}

public:

	ibString GetName() const override { return ibT("metadata_set_schedule"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("binding '%s' to the schedule %s"), ibMcpNameOf(params), ArgScheduleRegister().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Bind a calculation register to its SCHEDULE - an information register of working days or hours - "
			"as one value: the register, its resource that is the value, its date dimension, and the links a record finds "
			"its rows by. The register then publishes <Register>.ScheduleData: each record with every numeric resource of "
			"the schedule summed over its action period, actual action period, base period and registration period. "
			"Needs UseActionPeriod. Without `register` it reads the binding back.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId(), ArgScheduleRegister(), ArgScheduleValue(), ArgScheduleDate(), ArgScheduleLinks() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = ibMcpMetaDataNamed(params, refusal);
		if (metaData == nullptr)
			return false;

		ibValueMetaObject* object = ibMcpObjectNamed(params, refusal);
		if (object == nullptr)
			return false;

		// WHAT EACH PART MAY BE IS THE PROPERTY'S ANSWER (ibPropertyCalcSchedule) — the inspector asks the same one.
		ibPropertyCalcSchedule* property = dynamic_cast<ibPropertyCalcSchedule*>(object->GetProperty(ibT("Schedule")));
		if (property == nullptr) {
			refusal = ibString::Format(ibMcpText("'%s' is not a calculation register - only a calculation register has a schedule."), object->GetName());
			return false;
		}

		result.SetValue(ibT("object"), object->GetName());

		if (!ArgScheduleRegister().Given(params)) {
			Say(metaData, object, property->GetValueAsScheduleDesc(), result);
			return true;
		}

		ibCalcScheduleDescription scheduleDesc;
		const ibString registerName = ArgScheduleRegister().Text(params);

		if (!registerName.IsEmpty()) {

			ibString offered;
			ibPropertyChoiceList registers;
			property->GetValueList(registers);
			const ibAppMetaId schedule(Named(registers, registerName, offered));
			if (!schedule.IsOk()) {
				refusal = offered.IsEmpty()
					? ibMcpText("This application has no information register to hold a schedule.")
					: ibString::Format(ibMcpText("'%s' is not an information register of this application. It has: %s."), registerName, offered);
				return false;
			}
			scheduleDesc.SetSchedule(schedule, ibAppMetaId(), ibAppMetaId());

			// ONE PART OF THE SCHEDULE BY NAME, among those the property offers — or the refusal that lists them.
			const auto pick = [&refusal, &registerName](const ibPropertyChoiceList& list, const ibString& asked, const ibString& what) {
				ibString fits;
				const ibAppMetaId picked(Named(list, asked, fits));
				if (!picked.IsOk())
					refusal = fits.IsEmpty()
						? ibString::Format(ibMcpText("'%s' has no %s."), registerName, what)
						: ibString::Format(ibMcpText("The schedule's %s is one of: %s."), what, fits);
				return picked;
			};

			ibPropertyChoiceList values, dates;
			property->GetScheduleValueList(scheduleDesc, values);
			property->GetScheduleDateList(scheduleDesc, dates);
			const ibAppMetaId value = pick(values, ArgScheduleValue().Text(params), ibMcpText("resource holding a number"));
			if (!value.IsOk())
				return false;
			const ibAppMetaId date = pick(dates, ArgScheduleDate().Text(params), ibMcpText("dimension holding a date"));
			if (!date.IsOk())
				return false;
			scheduleDesc.SetSchedule(schedule, value, date);

			if (auto links = params.FindChild(ArgScheduleLinks().Name())) {
				ibPropertyChoiceList dimensions;
				property->GetScheduleLinkList(scheduleDesc, dimensions);
				for (const auto& link : links->Fields()) {

					ibString linkable;
					const ibAppMetaId dimension(Named(dimensions, link.first, linkable));
					if (!dimension.IsOk()) {
						refusal = ibString::Format(ibMcpText("'%s' is not a dimension of '%s' to link through (the date is not one). It has: %s."),
							link.first, registerName, linkable);
						return false;
					}

					ibString fits;
					ibPropertyChoiceList fields;
					property->GetScheduleFieldList(scheduleDesc, dimension, fields);
					const ibAppMetaId field(Named(fields, link.second.Kind() == ibDataKind::String ? link.second.AsString() : ibString(), fits));
					if (!field.IsOk()) {
						refusal = fits.IsEmpty()
							? ibString::Format(ibMcpText("'%s' has no dimension whose type meets '%s' - a dimension of the schedule links to a dimension."), object->GetName(), link.first)
							: ibString::Format(ibMcpText("'%s' links to one of: %s."), link.first, fits);
						return false;
					}
					scheduleDesc.SetLink(dimension, field);
				}
			}
		}

		if (!ibMcpApplyByHand(property, ibVariant(new ibVariantCalcSchedule(object, scheduleDesc)), refusal))
			return false;

		metaData->Modify(true);
		Say(metaData, object, scheduleDesc, result);
		ibMcpReportComplaints(result, object);
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolMetadataSetSchedule);


//---------------------------------------------------------------------------
// metadata_set_choice
//---------------------------------------------------------------------------
// ⭐⭐ HOW A FIELD IS CHOSEN, AS ONE VALUE — the same shape metadata_set_schedule has, for the same
// reason: the properties behind it (`TypeLink`, `ChoiceParameterLinks`, `ChoiceParameters`) are one subject, and a
// caller thinking about a field thinks about it whole.
//
// ⭐ EVERY PART IS CHECKED AGAINST THE PROPERTY'S OWN LIST, never against a rule spelled here: which
// fields may govern is ibChoiceLinkResolver::CanGovern through ibPropertyChoiceLink::GetValueList,
// which parameters exist is the target's own fields, which fields may supply a value is the holder's
// neighbours. A refusal names what IS offered, because a caller that cannot see the studio has no
// other way to find out.
class ibMcpToolMetadataSetChoice : public ibMcpTool {

	static const ibArg& ArgLink() {
		static const ibArg a(ibT("link"), ibArg::Kind::Text,
			ibMcpText("The field whose value decides the TYPE of this one, by name - a characteristic gives the type "
				"it declares, a field holding a type description gives that, and any other field gives the type of "
				"the value standing in it. Every field beside this one that holds anything is offered: the link is "
				"the choice of the COLUMN the type is pulled from, and what is pulled is that column's own answer. "
				"From a column of a tabular section the object's own fields are named through its reference, "
				"`Ref.<Field>`. An empty string takes the link off. Omitted, the link is left as it is."));
		return a;
	}
	static const ibArg& ArgGovernedType() {
		static const ibArg a(ibT("governed_type"), ibArg::Kind::Text,
			ibMcpText("Which of THIS field's types the link decides, spelled as metadata_set_type spells a type: "
				"CatalogRef.Goods. Needed only when the field holds more than one reference type; with one there is "
				"nothing to ask."));
		return a;
	}
	static const ibArg& ArgParameters() {
		static const ibArg a(ibT("parameters"), ibArg::Kind::Node,
			ibMcpText("What is shown in the list: {\"<field of the chosen object>\": \"<field beside this one>\"} - "
				"the first is filtered by the value of the second, a FIELD by name - or one reached through a reference "
				"beside it by the dot, any number of hops deep (`Counterparty.Region`). An owner is one of these rows and needs no "
				"mechanism of its own. To say what becomes of an already chosen value when that field changes, "
				"give a child instead of a name: {\"Owner\": {\"from\": \"Organisation\", \"on_change\": \"keep\"}} - "
				"`clear` (the default) or `keep`. An empty name removes that row. The rows given REPLACE the table. "
				"A fixed value is not a link: it goes in `values`."));
		return a;
	}
	static const ibArg& ArgValues() {
		static const ibArg a(ibT("values"), ibArg::Kind::Node,
			ibMcpText("The choice parameters - what is shown in the list by a FIXED value: {\"<field of the chosen object>\": "
				"<a value of its type>} - {\"Kind\": \"Goods\"} (an enumeration member by name), {\"DeletionMark\": false}, "
				"{\"Parent\": \"Services\"} (a predefined item by name). For a Boolean, an enumeration, a number, a string, a "
				"date or a reference - its value one its application declares: EmptyRef, a predefined item, a member; a value "
				"of data comes from a field, in `parameters`. A link of the same field wins where its field is filled. Null "
				"is the field's empty value. The rows given REPLACE the table: a field left out has no row."));
		return a;
	}

	// The choice as names, for the answer — read back in exactly the shape it is written in, and by the same
	// words metadata_get reads it in (mcpTool.cpp): one reading, so a write and a read cannot disagree.
	static void Say(const ibValueMetaObject* field, const ibChoiceTypeLinkDescription& linkDesc,
		const ibChoiceParameterLinksDescription& linksDesc, const ibChoiceParametersDescription& paramsDesc, ibDataNode& result)
	{
		ibMcpSayChoiceLink(field, linkDesc, result);
		ibMcpSayChoiceParameterLinks(field, linksDesc, result.Child(ibT("parameters")));
		ibMcpSayChoiceParameters(field, paramsDesc, result.Child(ibT("values")));
	}

public:

	ibString GetName() const override { return ibT("metadata_set_choice"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("setting how '%s' is chosen"), ibMcpNameOf(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("How a field is filled in: which LIST opens for it, and WHAT IS SHOWN in that list.\n"
			"\n"
			"`parameters` - the attribute's ChoiceParameterLinks - decide what is shown. Each row is one pair - a field OF WHAT IS BEING CHOSEN, "
			"and the field BESIDE THIS ONE whose value it must equal - and you are not limited to one: "
			"{\"Owner\": \"Counterparty\", \"Organisation\": \"Organisation\", \"Export\": \"Export\"} shows "
			"the contracts of this counterparty, of this organisation, export or not as the document says. "
			"The rows AND together. Warehouses of the chosen company, price kinds of the chosen agreement, "
			"employees of the chosen department - every narrowing there is, is rows of these pairs.\n"
			"A row narrows by whatever that field holds, False and empty included.\n"
			"`values` - its ChoiceParameters - narrow by a FIXED VALUE, in the field's type: {\"Kind\": \"Goods\", \"DeletionMark\": false} "
			"shows only goods warehouses not marked for deletion. A value is held for a Boolean, an enumeration, a "
			"number, a string, a date, or a reference its application declares - a predefined item by its name, "
			"`EmptyRef` ({\"Parent\": \"Services\"}); a catalog item or a document a person enters comes from a field, "
			"through `parameters`. A row of `parameters` naming the same field wins where its field is filled.\n"
			"A SUBORDINATE CATALOG'S OWNER IS ONE SUCH ROW and nothing more, written for you when the "
			"field's type is set: there is no owner mechanism to look for, and none to build.\n"
			"\n"
			"`link` decides the field's TYPE - it names ONE neighbour, and what stands in that neighbour "
			"settles it, so nobody is asked to repeat a type the model already knows. Reach for it with a "
			"chart of characteristic types wherever the type has to change with what somebody picked: a "
			"questionnaire (the question is the kind, the answer is the value), barcodes, user settings. "
			"It is not only a chart: any neighbour carrying a type will do - a field holding a type "
			"description, or a reference to something with such a field of its own.\n"
			"\n"
			"Both halves apply to a form control and to a table column alike; inside a tabular section the "
			"neighbours are the other columns of the same row and the object's fields above it, named "
			"`Ref.<Field>` - a Warehouse of the header and a Warehouse of the row are two names. "
			"A form's field or column narrows ON TOP of this by settings of its own - form_set its "
			"ChoiceParameterLinks, ChoiceParameters, ChoiceForm. Which form opens is the attribute's "
			"ChoiceForm, set by metadata_set. "
			"A value chosen within a field is EMPTIED "
			"when that field changes - on the server too, so the order of assignments in a script matters: "
			"the counterparty before the contract, the kind before the value.\n"
			"Called with only `id` it reads back what is set; choice_preview runs it and shows what it does. "
			"The corpus has the whole subject: pattern_read {name: \"choice-links\"}.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId(), ArgLink(), ArgGovernedType(), ArgParameters(), ArgValues() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = ibMcpMetaDataNamed(params, refusal);
		if (metaData == nullptr)
			return false;

		ibValueMetaObject* object = ibMcpObjectNamed(params, refusal);
		if (object == nullptr)
			return false;

		// WHAT EACH PART MAY BE IS THE PROPERTIES' ANSWER — the inspector asks the same ones.
		ibPropertyChoiceLink* linkProperty = dynamic_cast<ibPropertyChoiceLink*>(object->GetProperty(ibT("TypeLink")));
		ibPropertyChoiceParameterLinks* paramsProperty = dynamic_cast<ibPropertyChoiceParameterLinks*>(object->GetProperty(ibT("ChoiceParameterLinks")));
		// …and the fixed ones by the value the property holds (#773).
		ibProperty* fixedProperty = object->GetProperty(ibT("ChoiceParameters"));
		const ibVariantChoiceParameters* fixed = nullptr;
		if (linkProperty == nullptr || paramsProperty == nullptr || fixedProperty == nullptr
			|| !fixedProperty->GetValue().ConvertToValue(fixed)) {
			refusal = ibString::Format(
				ibMcpText("'%s' is not a field that is chosen into - only an attribute, a dimension, a resource or a "
					"column has a link and choice parameters."), object->GetName());
			return false;
		}

		result.SetValue(ibT("object"), object->GetName());

		ibChoiceTypeLinkDescription linkDesc = linkProperty->GetValueAsLinkDesc();
		ibChoiceParameterLinksDescription paramsDesc = paramsProperty->GetValueAsParameterLinksDesc();
		ibChoiceParametersDescription valuesDesc = fixed->GetParametersDesc();

		if (!ArgLink().Given(params) && !ArgGovernedType().Given(params) && !params.FindChild(ArgParameters().Name())
			&& !params.FindChild(ArgValues().Name())) {
			Say(object, linkDesc, paramsDesc, valuesDesc, result);
			return true;
		}

		// ---- the link by type -------------------------------------------------------------------
		if (ArgLink().Given(params)) {

			const ibString governing = ArgLink().Text(params);
			linkDesc.Clear();   // an empty name takes the link off, and the governed type goes with it

			if (!governing.IsEmpty()) {
				// The number only says which row of the list; what is placed is the row's value — the link, with the
				// path it stores (ibVariantChoiceLink::GetValueList).
				ibString offered;
				ibPropertyChoiceList fields;
				linkProperty->GetValueList(fields);
				const std::int64_t row = Named(fields, governing, offered);
				const ibVariantChoiceLink* chosen = nullptr;
				for (unsigned int idx = 0; row != 0 && idx < fields.GetCount(); idx++) {
					if (fields.GetId(idx) == row)
						chosen = linkProperty->find_cell_variant<ibVariantChoiceLink>(fields.GetValue(idx));
				}
				if (chosen == nullptr) {
					refusal = offered.IsEmpty()
						? ibString::Format(ibMcpText("Nothing beside '%s' carries a type to give it: a link names a "
							"characteristic or a field holding a type description."), object->GetName())
						: ibString::Format(ibMcpText("'%s' cannot decide the type of '%s'. These can: %s."),
							governing, object->GetName(), offered);
					return false;
				}
				linkDesc.m_source = chosen->GetLinkDesc().m_source;
			}
		}

		// ---- which of this field's types it decides ---------------------------------------------
		// ⭐ SPELLED AS A TYPE, the way metadata_set_type takes one (CatalogRef.Goods). A field may hold a
		// catalog and a document of the same name; the studio tells them apart by their pictures, and a
		// caller without pictures was handed whichever came last. A bare name is still taken while only
		// one of the field's types carries it.
		if (ArgGovernedType().Given(params)) {

			const ibString governed = ArgGovernedType().Text(params);
			linkDesc.m_governedType = 0;

			if (!governed.IsEmpty()) {
				ibPropertyChoiceList types;
				ibFieldReferenceTypes(object, types);

				ibString offered;
				std::vector<ibClassId> named;
				for (unsigned int idx = 0; idx < types.GetCount(); idx++) {
					const ibClassId clsid = metaData->GetIdObjectFromMetaId(types.GetId(idx), ibCtorObjectMetaType::ibCtorObjectMetaType_Reference);
					const ibString typeName = metaData->GetNameObjectFromId(clsid);
					offered << (offered.IsEmpty() ? ibT("") : ibT(", ")) << typeName;
					if (typeName.IsSameAs(governed, false) || types.GetName(idx).IsSameAs(governed, false))
						named.push_back(clsid);
				}

				if (named.size() != 1) {
					refusal = offered.IsEmpty()
						? ibString::Format(ibMcpText("'%s' holds no reference type for a link to decide."), object->GetName())
						: named.empty()
						? ibString::Format(ibMcpText("'%s' is not one of the types '%s' holds. It holds: %s."),
							governed, object->GetName(), offered)
						: ibString::Format(ibMcpText("'%s' names more than one of the types '%s' holds - say which: %s."),
							governed, object->GetName(), offered);
					return false;
				}
				linkDesc.m_governedType = named.front();
			}
		}

		// ---- what is shown in the list ----------------------------------------------------------
		if (auto rows = params.FindChild(ArgParameters().Name())) {
			if (!ibMcpReadChoiceParameterLinks(object, object->GetName(), *rows, paramsDesc, refusal))
				return false;
		}
		if (auto rows = params.FindChild(ArgValues().Name())) {
			if (!ibMcpReadChoiceParameters(object, object->GetName(), *rows, valuesDesc, refusal))
				return false;
		}

		// ⭐ THROUGH THE DOOR A MOUSE CLICK USES — the gate needs an old value and a new one to offer the
		// owner, which is why each half is edited on a copy above and handed over whole.
		if (!ibMcpApplyByHand(linkProperty, ibVariant(new ibVariantChoiceLink(object, linkDesc)), refusal))
			return false;
		if (!ibMcpApplyByHand(paramsProperty, ibVariant(new ibVariantChoiceParameterLinks(object, paramsDesc)), refusal))
			return false;
		if (!ibMcpApplyByHand(fixedProperty, ibVariant(new ibVariantChoiceParameters(object, valuesDesc)), refusal))
			return false;

		metaData->Modify(true);
		// What the properties hold now, not the copy handed over: a fixed value is held to its parameter where the table
		// is read (#773, ibVariantChoiceParameters::RefreshParametersDesc), and 3.257 sent to a Number(5,2) is 3.26.
		const ibVariantChoiceParameters* written = nullptr;
		fixedProperty->GetValue().ConvertToValue(written);
		Say(object, linkProperty->GetValueAsLinkDesc(), paramsProperty->GetValueAsParameterLinksDesc(),
			written != nullptr ? written->GetParametersDesc() : ibChoiceParametersDescription(), result);
		ibMcpReportComplaints(result, object);
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolMetadataSetChoice);


//---------------------------------------------------------------------------
// choice_preview
//---------------------------------------------------------------------------
// ⭐⭐ WHAT A FIELD'S CHOICE DOES, RUN RATHER THAN DESCRIBED. metadata_set_choice says how a field is
// chosen; this chooses — through the pieces a form's field goes through, in the order it goes through
// them: the neighbours are written by the record's own writes, ibChoiceLinkResolver::Resolve gives the
// condition the control asks for, the list is made from it by the creator a choice form's list comes
// from, and a new item is filled the way Add in that list fills it (ibChoiceLinkResolver::Fill).
//
// ⚠ THE RECORD IS NEW, IN MEMORY, AND NEVER WRITTEN. In the studio the creator hands out the module's one shape
// rather than an object of its own, and makes it anew for each question (InitializeObject: the owner's fields as they
// stand now, no lines but the one this tool adds) — so a question sees neither a field it predates nor an earlier one's row.
// ⚠ AND A CONTROL IS NOT ON THIS ROAD: how a form finds the record or the row it stands on is not
// exercised here. That is what a person clicking is for.
class ibMcpToolChoicePreview : public ibMcpTool {

	static const ibArg& ArgValues() {
		static const ibArg a(ibT("values"), ibArg::Kind::Node,
			ibMcpText("The neighbours to fill in first, by name: {\"Counterparty\": \"Vector\", \"Export\": true}. "
				"Named as metadata_set_choice names them - from a column, the object's own fields as "
				"`Ref.<Field>`. A text given for a reference is looked for by code or description, the way "
				"a form's field looks for typed text; a date, or anything JSON cannot say, goes packed "
				"(value_pack). Omitted, every neighbour is empty - which is worth asking about too."));
		return a;
	}
	static const ibArg& ArgList() {
		static const ibArg a(ibT("list"), ibArg::Kind::Text,
			ibMcpText("Which list to open when the field may refer to more than one kind, spelled as "
				"metadata_set_type spells a type: CatalogRef.Goods. With one there is nothing to ask."));
		return a;
	}
	static const ibArg& ArgRows() {
		static const ibArg a(ibT("rows"), ibArg::Kind::Whole,
			ibMcpText("How many rows of the list to show. Default 10."));
		return a;
	}

	// ⭐ THE RECORD THE FIELD STANDS IN, and the one write it is filled through. The values keep what they
	// point at alive: a row lives as long as the object above it is held.
	struct ibPreviewRecord {
		ibValue object;   // what owns it all
		ibValue line;     // the row, where the field is a column — or a register keeps no single record
		ibChoiceHolder holder;
		std::function<bool(const ibValueMetaObjectAttributeBase*, const ibValue&)> write;
	};

	// A ROW, ADDED THE WAY A SCRIPT ADDS ONE — the table's own `Add`, which answers with the row it made.
	// No class is named to reach it: every table that takes rows answers to that word.
	static bool AddLine(ibValueModel* table, ibPreviewRecord& into)
	{
		const long add = table != nullptr ? table->FindMethod(ibT("Add")) : ibNOT_FOUND;
		ibValue added;
		if (add == ibNOT_FOUND || !table->CallAsFunc(add, added, nullptr, 0))
			return false;
		const ibValuePtr<ibValueModel::ibValueModelReturnLine> line(added);
		if (!line)
			return false;
		into.line = added;
		into.holder = ibChoiceHolder(line->GetOwnerModel(), line->GetLineItem());
		return true;
	}

	// WHERE THE FIELD STANDS, made new: a row of its section for a column, a record of its register for
	// a register's field (the record manager where the register has one, else a line of a record set),
	// an object for a field of an object.
	static bool MakeRecord(const ibValueMetaObjectAttributeBase* field, ibPreviewRecord& into)
	{
		const ibValueMetaObject* owner = field->GetParent();

		ibValueMetaObjectTableData* section = nullptr;
		if (owner->ConvertToValue(section)) {
			ibValueMetaObjectRecordData* data = nullptr;
			if (!section->GetParent()->ConvertToValue(data))
				return false;
			const ibValuePtr<ibValueRecordDataObject> object = data->CreateRecordDataObjectValue();
			if (!object || !AddLine(object->GetTableByMetaId(section->GetAppMetaId()), into))
				return false;
			into.object = object;
			into.holder.m_source = object;   // …and the header above the row, for a link that names it
			into.write = [object, section, line = into.line](const ibValueMetaObjectAttributeBase* neighbour, const ibValue& value) {
				ibValueModel::ibValueModelReturnLine* row = nullptr;
				if (neighbour->GetParent() == section && line.ConvertToValue(row))
					return row->SetValueByMetaId(neighbour->GetAppMetaId(), value);
				return object->SetValueByMetaId(neighbour->GetAppMetaId(), value);
			};
			return true;
		}

		ibValueMetaObjectRegisterData* reg = nullptr;
		if (owner->ConvertToValue(reg)) {
			if (const ibValuePtr<ibValueRecordManagerObject> record = reg->CreateRecordManagerObjectValue()) {
				into.object = record;
				into.holder = ibChoiceHolder(record);
				into.write = [record](const ibValueMetaObjectAttributeBase* neighbour, const ibValue& value) {
					return record->SetValueByMetaId(neighbour->GetAppMetaId(), value);
				};
				return true;
			}
			const ibValuePtr<ibValueRecordSetObject> set = reg->CreateRecordSetObjectValue();
			if (!set || !AddLine(set, into))
				return false;
			into.object = set;
			into.write = [line = into.line](const ibValueMetaObjectAttributeBase* neighbour, const ibValue& value) {
				ibValueModel::ibValueModelReturnLine* row = nullptr;
				return line.ConvertToValue(row) && row->SetValueByMetaId(neighbour->GetAppMetaId(), value);
			};
			return true;
		}

		ibValueMetaObjectRecordData* data = nullptr;
		if (owner->ConvertToValue(data)) {
			const ibValuePtr<ibValueRecordDataObject> object = data->CreateRecordDataObjectValue();
			if (!object)
				return false;
			into.object = object;
			into.holder = ibChoiceHolder(object);
			into.write = [object](const ibValueMetaObjectAttributeBase* neighbour, const ibValue& value) {
				return object->SetValueByMetaId(neighbour->GetAppMetaId(), value);
			};
			return true;
		}

		return false;
	}

	// A NEIGHBOUR'S VALUE FROM WHAT THE CALLER WROTE. Text is looked for, as a form's field looks for typed
	// text (FindValue: a reference by code or description, a number or a date read from it); what JSON
	// cannot say comes packed. Nothing said - null or an empty text - is the type's empty value, as a field
	// cleared is (ibFieldViewInput): FindValue lists every value for an empty text (#876).
	static ibValue ValueOf(const ibMetaData* metaData, const ibValueMetaObjectAttributeBase* neighbour,
		const ibDataNode& values, const ibString& name)
	{
		if (auto packed = values.FindChild(name))
			return ibDeserializeValue(*packed, metaData);

		auto said = values.FindField(name);
		if (!said)
			return ibValue();

		switch (said->Kind()) {
			case ibDataKind::Bool:   return ibValue(said->AsBool());
			case ibDataKind::Number: return ibValue(said->AsNumber());
			case ibDataKind::String: {
				if (said->AsString().IsEmpty())
					return neighbour->AdjustValue();
				std::vector<ibValue> found;
				if (neighbour->AdjustValue().FindValue(said->AsString(), ibChoiceCondition(), found) && !found.empty())
					return found.front();
				return neighbour->AdjustValue(ibValue(said->AsString()));
			}
			default: return neighbour->AdjustValue();
		}
	}

	static ibString Spelled(const ibValue& value)
	{
		return ibString::Format(ibT("%s [%s]"), value.GetString(), value.GetClassName());
	}

public:

	ibString GetName() const override { return ibT("choice_preview"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("choosing into '%s'"), ibMcpNameOf(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("RUN a field's choice and say what came out - the check that what metadata_set_choice "
			"set does what it was meant to. It answers which types the field offers (and whether its link "
			"settled them), the condition its list opens with - every parameter with the value it took - the "
			"first rows of that list, and what a new item added in that list is born with.\n"
			"\n"
			"The field stands in a NEW record of its owner, made in memory and never written: an object for a "
			"field of an object, a row of the section for a column, a record of the register for a register's "
			"field. `values` fills its neighbours first, through the record's own writes - the same ones a "
			"form's field makes.\n"
			"\n"
			"What it does not pass through is a form: how a control finds the record it stands on. Everything "
			"after that is the road a person's choice takes.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId(), ArgValues(), ArgList(), ArgRows() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibMetaData* metaData = ibMcpMetaDataNamed(params, refusal);
		if (metaData == nullptr)
			return false;

		ibValueMetaObject* object = ibMcpObjectNamed(params, refusal);
		if (object == nullptr)
			return false;

		const ibValueMetaObjectAttributeBase* field = nullptr;
		ibPreviewRecord at;
		if (!object->ConvertToValue(field) || !MakeRecord(field, at)) {
			refusal = ibString::Format(
				ibMcpText("'%s' is not a field that is chosen into - an attribute, a dimension, a resource or a "
					"column is."), object->GetName());
			return false;
		}
		result.SetValue(ibT("field"), object->GetName());

		// ---- the neighbours, written first ------------------------------------------------------
		// Named out of the same list metadata_set_choice names them from, so the two tools spell a
		// neighbour alike.
		if (auto values = params.FindChild(ArgValues().Name())) {

			const std::vector<ibChoiceHolderField> sources = ibChoiceHolderFields(object);

			std::vector<ibString> given;
			for (const auto& value : values->Fields())
				given.push_back(value.first);

			for (const ibString& name : given) {
				ibString offered;
				const ibChoiceHolderField* named = nullptr;
				for (const ibChoiceHolderField& candidate : sources) {
					offered << (offered.IsEmpty() ? ibT("") : ibT(", ")) << candidate.m_spelled;
					if (named == nullptr && candidate.m_spelled.IsSameAs(name, false))
						named = &candidate;
				}
				const ibValueMetaObjectAttributeBase* neighbour = named != nullptr
					? metaData->FindAnyObjectByFilter<ibValueMetaObjectAttributeBase>(named->m_path.GetLeaf(), true) : nullptr;
				if (neighbour == nullptr) {
					refusal = offered.IsEmpty()
						? ibString::Format(ibMcpText("'%s' stands beside no other field to fill in."), object->GetName())
						: ibString::Format(ibMcpText("'%s' is not a field standing beside '%s'. These are: %s."),
							name, object->GetName(), offered);
					return false;
				}
				const ibValue value = ValueOf(metaData, neighbour, *values, name);
				if (!at.write(neighbour, value)) {
					refusal = ibString::Format(ibMcpText("'%s' did not take %s."), name, Spelled(value));
					return false;
				}
			}
		}

		// ---- the condition, as the control asks for it ------------------------------------------
		const ibChoiceCondition condition = ibChoiceLinkResolver::Resolve(at.holder, field->GetAppMetaId(), field->GetTypeDesc());

		// ⭐ WHAT A LINK BY TYPE SETTLES, ASKED THE WAY A WRITE ASKS IT. A condition used to carry a
		// settled type description computed here a second way; it narrowed no list and this report was
		// its only reader, so it is gone. Bringing an EMPTY value through the link gives a value of
		// whatever the link settles on, and its class is the answer (2026-09-24).
		ibValue broughtIn;
		if (!ibChoiceLinkResolver::Adjust(at.holder, field->GetTypeLink(), ibValue(), broughtIn))
			broughtIn = field->AdjustValue(ibValue());   // the field's own adjustment, as the write falls back to
		const ibClassId settled = field->GetTypeLink().IsOk() ? broughtIn.GetClassType() : 0;

		std::vector<ibDataValue> types;
		std::vector<ibClassId> lists;
		const auto offer = [&lists](const ibClassId& list) {
			if (std::find(lists.begin(), lists.end(), list) == lists.end())
				lists.push_back(list);
		};
		for (const ibClassId& clsid : ibOpenBarriers(field->GetTypeValueDesc(), metaData).GetClsidList()) {
			if (settled != 0 && clsid != settled)
				continue;   // the link has decided this field's type; the rest is not on offer
			types.push_back(ibDataValue::String(metaData->GetNameObjectFromId(clsid)));
			// A reference opens its list; an "any" — CatalogRef, AnyRef — any list of its facade, every reference
			// its bits admit (ibOpenBarriers), as the picker offers them: nothing opens "a CatalogRef", and a barrier
			// left with none opens nothing.
			if (IsReference(clsid) && !clsid_is_any(clsid))
				offer(clsid);
		}
		result.AddField(ibT("types"), ibDataValue::Array(types));
		result.SetValue(ibT("settled_by_link"), settled != 0);
		result.SetValue(ibT("asks_type_first"), types.size() > 1 || lists.size() > 1);

		auto parameters = std::make_shared<ibDataNode>();
		for (const std::pair<const ibString, ibValue>& parameter : condition.m_parameters)
			parameters->SetValue(parameter.first, Spelled(parameter.second));
		result.AddField(ibT("parameters"), ibDataValue::Child(parameters));

		// ---- which list opens -------------------------------------------------------------------
		ibClassId chosen = lists.size() == 1 ? lists.front() : 0;
		if (ArgList().Given(params)) {
			chosen = 0;
			ibString named;
			for (const ibClassId& clsid : lists) {
				const ibString name = metaData->GetNameObjectFromId(clsid);
				named << (named.IsEmpty() ? ibT("") : ibT(", ")) << name;
				if (name.IsSameAs(ArgList().Text(params), false))
					chosen = clsid;
			}
			if (chosen == 0) {
				refusal = named.IsEmpty()
					? ibString::Format(ibMcpText("'%s' opens no list - it refers to nothing."), object->GetName())
					: ibString::Format(ibMcpText("'%s' is not a list '%s' opens. It opens: %s."),
						ArgList().Text(params), object->GetName(), named);
				return false;
			}
		}
		if (chosen == 0) {
			result.SetValue(ibT("list"), lists.empty()
				? ibMcpText("none - the field refers to nothing, so a value is typed in rather than chosen")
				: ibMcpText("the picker asks which type first - name one as `list` to open it"));
			return true;
		}

		const ibCtorMetaValueType* ctor = metaData->GetTypeCtor(chosen);
		const ibValueMetaObject* target = ctor != nullptr ? ctor->GetMetaObject() : nullptr;
		ibValueMetaObjectRecordDataRef* reference = nullptr;
		if (target == nullptr || !target->ConvertToValue(reference)) {
			refusal = ibString::Format(ibMcpText("'%s' is not a list this application can open."),
				metaData->GetNameObjectFromId(chosen));
			return false;
		}
		result.SetValue(ibT("list"), metaData->GetNameObjectFromId(chosen));

		// ⭐ THE LIST A CHOICE FORM OPENS — its creator, handed the request the control hands a form. The
		// narrowing is the creator's (a filter per parameter); a hierarchy's tree is not, so the rows come
		// flat.
		const ibCreateRequest create(field->GetSelectMode(), condition);
		const ibValuePtr<ibValueDynamicList> list(
			ibCreateList(create, reference->GetQueryable(), nullptr, ibDynamicListView_Choice));
		ibDataViewItemArray items;
		list->GetFirstFetch(ibDataViewItem(), ibDataViewItem(),
			ArgRows().Given(params) ? static_cast<int>(ArgRows().Whole(params)) : 10, items);
		std::vector<ibDataValue> rows;
		for (size_t idx = 0; idx < items.size(); idx++)
			rows.push_back(ibDataValue::String(list->GetItemSelectValue(items[idx]).GetString()));
		result.AddField(ibT("rows"), ibDataValue::Array(rows));

		// ---- what a new item is born with -------------------------------------------------------
		ibValueMetaObjectRecordDataMutableRef* creatable = nullptr;
		if (!condition.m_parameters.empty() && target->ConvertToValue(creatable)) {
			if (const ibValuePtr<ibValueRecordDataObject> born = creatable->CreateRecordDataObjectValue()) {
				ibChoiceHolder bornIn(born);
				ibChoiceLinkResolver::Fill(bornIn, create);

				auto with = std::make_shared<ibDataNode>();
				for (const std::pair<const ibString, ibValue>& parameter : condition.m_parameters) {
					const ibValueMetaObjectAttributeBase* filled =
						creatable->FindAnyObjectByFilter<ibValueMetaObjectAttributeBase>(parameter.first);
					ibValue value;
					if (filled != nullptr && born->GetValueByMetaId(filled->GetAppMetaId(), value))
						with->SetValue(parameter.first, Spelled(value));
				}
				result.AddField(ibT("born_with"), ibDataValue::Child(with));
			}
		}

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolChoicePreview);
