////////////////////////////////////////////////////////////////////////////
//	Description : the type tools — the vocabulary this platform speaks
////////////////////////////////////////////////////////////////////////////
//
// WHY THIS EXISTS. Everything a caller writes — a variable's declared type, an
// attribute's type, a query's CAST — is spelled with a name that means
// something only here. Without a way to ASK, a generating caller invents names
// that look right and are not, and finds out at compile time if it is lucky.
//
// The answer comes from the class factory, which is the one place every type
// registers itself (VALUE_TYPE_REGISTER, METADATA_TYPE_REGISTER and their
// family). No list is kept here: a type added tomorrow is answerable the day it
// registers, and a type that stops existing stops being offered.
//
// ⭐ IT ANSWERS THE CLASSIFICATION, not a bare list of words. A caller needs to
// know that "Catalog" is a metatype it can create and "Array" is a value it can
// construct — a distinction it would otherwise have to guess from the spelling.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"

#include "core/compiler/translateCode.h"  // ibTranslateCode::GetKeyWord — the language spells its own words
#include "backend/metadataApplication.h"   // the application's own type registry
#include "backend/objCtor.h"

namespace {

// The factory's kinds, in the caller's words. Kept as a table so the tool that
// FILTERS and the answer that LABELS cannot disagree — they read the same rows.
struct KindRow {
	const ibChar*     m_word;
	ibCtorObjectType  m_kind;
};

const KindRow s_kinds[] = {
	{ ibT("primitive"), ibCtorObjectType_object_primitive },
	{ ibT("value"),     ibCtorObjectType_object_value     },
	{ ibT("control"),   ibCtorObjectType_object_control   },
	{ ibT("system"),    ibCtorObjectType_object_system    },
	{ ibT("enum"),      ibCtorObjectType_object_enum      },
	{ ibT("context"),   ibCtorObjectType_object_context   },
	{ ibT("metadata"),  ibCtorObjectType_object_metadata  },
	{ ibT("metaValue"), ibCtorObjectType_object_meta_value },
};

// The name filter, in one place so the engine's types and the application's own are narrowed by
// the same rule. An empty query keeps everything — "no filter" is not "match nothing".
bool NameWanted(const ibString& name, const ibString& query)
{
	return query.IsEmpty() || ibMcpWordsFound(name, query) > 0;
}

void AppendKind(const KindRow& row, const ibString& query, std::vector<ibDataValue>& types)
{
	for (const ibCtorAbstractType* ctor : ibValue::GetListCtorsByType(row.m_kind)) {

		if (ctor == nullptr)
			return;

		if (!NameWanted(ctor->GetClassName(), query))
			continue;

		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->SetValue(ibT("name"), ctor->GetClassName());
		entry->SetValue(ibT("kind"), ibString(row.m_word));
		entry->AddField(ibT("id"), ibDataValue::UInt((std::uint64_t)ctor->GetClassType()));

		types.push_back(ibDataValue::Child(entry));
	}
}

using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgName()
{
	static const ibArg s_a(ibT("name"), ibArg::Kind::Text,
		ibMcpText("The type's name as type_list gives it - 'Array', 'Structure', 'ValueTable'... "
			"Give this OR `typeId`."));
	return s_a;
}

// ⭐⭐ A TYPE ADDRESSED BY ITS CLASS ID — and the id is not a label, it is the whole handle.
//
// type_list answers with an `id` beside every name and there was no door that took one back. For a
// application type that matters twice over: the NAME of a reference type carries the object's own
// name (`CatalogRef.Goods`), so a rename breaks every note that quoted it, while the id does not
// move (Max, 2026-09-09: *"a converter from classId to metaId, name, kind and so on"*).
//
// And the id resolves to more than the type: through the ctor it names the METAOBJECT that declares
// it and WHAT KIND of thing it is — a reference, a manager, an object — so one number answers
// "what is this, whose is it, and what can it do" in a single call.
const ibArg& ArgTypeId()
{
	static const ibArg s_a(ibT("typeId"), ibArg::Kind::Whole,
		ibMcpText("The type's CLASS ID instead of its name - the `id` type_list gives beside each. "
			"Steadier than the name, because a reference type's name contains the object's own name "
			"and a rename moves it. Answers the same as `name` does, plus what the id resolves to: "
			"the metaobject that declares the type, and whether it is a reference, a manager, an "
			"object, a selection or a record set."));
	return s_a;
}

} // namespace

void ibMcpLanguageTypes(const ibString& query, std::vector<ibDataValue>& types)
{
	for (const KindRow& row : s_kinds) {
		if (row.m_kind == ibCtorObjectType_object_value || row.m_kind == ibCtorObjectType_object_enum
			|| row.m_kind == ibCtorObjectType_object_system)
			AppendKind(row, query, types);
	}
}

//---------------------------------------------------------------------------
// type_list
//---------------------------------------------------------------------------
class ibMcpToolTypeList : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("type_list"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("looking through the available types");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Every type this platform knows, with what each one IS: a primitive, a value "
			"class you can construct, a metadata kind you can create, a control, an "
			"enumeration. Ask before writing a type name - the vocabulary is this "
			"application's, not a general one.");
	}

	// 🛑 AN ARGUMENT THE TOOL READS AND DOES NOT DECLARE IS AN ARGUMENT NOBODY CAN USE — and worse,
	// it makes every OTHER word look accepted: a caller passing `query` (the word every other
	// search here takes) got the whole list back and no complaint, because an undeclared name is
	// checked against nothing. `kind` was read in Call and declared nowhere.
	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const ibMcpArgument s_kind(ibT("kind"), ibMcpArgument::Kind::Text,
			ibMcpText("Narrow it to one kind of type: primitive, value, control, system, enum, "
				"context, metadata, metaValue, application. Omit for all of them. This is not a "
				"search - it filters by kind, and a word that is not one of these is refused."));

		// ⭐ NARROWING BY NAME, because the question is almost never "list everything" — it is
		// "does this platform HAVE an X". Answering that with the whole vocabulary costs the caller
		// several kilobytes to learn one yes or no (measured 2026-09-09: asking whether a `Map`
		// exists returned some three hundred names). The matcher is the SAME one mcp_search uses,
		// so `map`, `Ref\..*` and `table|array` mean here exactly what they mean there — a second
		// spelling of "search" is a second thing for a caller to hold.
		static const ibMcpArgument s_name(ibT("name"), ibMcpArgument::Kind::Text,
			ibMcpText("Narrow it to types whose NAME matches - words, or a regular expression when "
				"the query carries | \\ [ ] ^ $ or .* ('map', 'table|array', 'CatalogRef\\..*'). "
				"Combines with `kind`. Omit for all of them; a query that matches nothing answers "
				"with an empty list rather than a refusal, because 'this platform has no such type' "
				"is the answer."));

		static const std::vector<ibMcpArgument> s_arguments = { s_kind, s_name };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const ibString wanted = params.GetValue<ibString>(ibT("kind"));
		const ibString query = params.GetValue<ibString>(ibT("name"));

		std::vector<ibDataValue> types;
		bool matched = false;

		for (const KindRow& row : s_kinds) {
			if (!wanted.IsEmpty() && !wanted.IsSameAs(row.m_word, false))
				continue;

			matched = true;
			AppendKind(row, query, types);
		}

		// A KIND NOBODY HAS IS A REFUSAL, not an empty answer: "there are no
		// controls" and "control is not a word here" are different, and only one
		// of them means try again differently.
		if (!matched && !wanted.IsSameAs(ibT("application"), false)) {
			refusal = ibString::Format(
				ibMcpText("'%s' is not a kind of type. Try: primitive, value, control, system, enum, "
				  "context, metadata, metaValue, application."), wanted);
			return false;
		}

		// ⚠ AND THE APPLICATION'S OWN, which the loop above cannot see.
		//
		// The global factory holds what the ENGINE registers; an application's
		// types — CatalogRef.Goods, a document's object, a register's record set —
		// live in the metadata's own registry, because they exist only against the
		// tree that declared them. Asked only of the factory, this answered with
		// 43 metatypes and not one type of the application in front of it, while
		// `CatalogRef.Goods` resolved perfectly well by name: the vocabulary was
		// there and the listing did not show it.
		if (wanted.IsEmpty() || wanted.IsSameAs(ibT("application"), false)) {

			if (activeMetaData != nullptr && activeMetaData->IsOpen()) {
				for (const ibCtorMetaValueType* ctor : activeMetaData->GetListCtorsByType()) {

					if (ctor == nullptr)
						continue;

					if (!NameWanted(ctor->GetClassName(), query))
						continue;

					std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
					entry->SetValue(ibT("name"), ctor->GetClassName());
					entry->SetValue(ibT("kind"), ibString(ibT("application")));
					entry->AddField(ibT("id"), ibDataValue::UInt((std::uint64_t)ctor->GetClassType()));

					types.push_back(ibDataValue::Child(entry));
				}
			}
		}

		result.AddField(ibT("found"), ibDataValue::Int((std::int64_t)types.size()));
		result.AddField(ibT("types"), ibDataValue::Array(types));

		// ⭐ "THIS PLATFORM HAS NO SUCH TYPE" IS AN ANSWER, and it is usually the one being asked
		// for. Said in words rather than left as an empty array, because an empty array is also
		// what a mistyped filter looks like — and the two want opposite next moves.
		if (types.empty() && !query.IsEmpty()) {
			result.SetValue(ibT("note"), ibString::Format(
				ibMcpText("No type's name matches '%s'. If that was the question, the answer is that this "
				  "platform has none - do not reach for it in script. If it was a guess at the "
				  "spelling, ask again without `name` and read the vocabulary."), query));
		}

		return true;
	}
};

MCP_TOOL_REGISTER(ibMcpToolTypeList);

//---------------------------------------------------------------------------
// type_members
//---------------------------------------------------------------------------
//
// WHAT AN OBJECT IS MADE OF — the same question the editor answers after a dot,
// asked without a caret. A value carries its own member table: methods with the
// call form the platform itself would show, their arity, and whether each
// RETURNS anything (a function) or does not (a procedure); properties beside
// them.
//
// ⚠ IT CREATES ONE TO ASK IT. Members are per-instance here — a type fills its
// table when it is built — so the only honest way to answer is to build one and
// look. Anything that cannot be built without arguments says so instead of
// answering an empty list, because "no members" and "I could not make one" are
// different facts and only one of them means stop asking.
//
class ibMcpToolTypeMembers : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("type_members"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("looking at what %s can do"),
			ArgName().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("What a type offers: its methods with their call form and whether each returns a "
			"value, and its properties. This is what the editor shows after a dot, asked by "
			"name instead of by cursor position.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgName(), ArgTypeId() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibString name = ArgName().Text(params);

		// BY ID: turned into the name this tool already works in, so there is ONE road below and
		// the two addresses cannot answer differently.
		if (auto asked = params.FindField(ArgTypeId().Name());
			asked && asked->Kind() == ibDataKind::Number) {

			const ibClassId clsid = (ibClassId)asked->AsUInt();

			if (activeMetaData != nullptr && activeMetaData->IsOpen())
				if (const ibCtorMetaValueType* byId = activeMetaData->GetTypeCtor(clsid))
					name = byId->GetClassName();

			if (name.IsEmpty())
				if (const ibCtorAbstractType* byId = ibValue::GetAvailableCtor(clsid))
					name = byId->GetClassName();

			if (name.IsEmpty()) {
				refusal = ibString::Format(
					ibMcpText("No type carries the class id %s. type_list gives the id beside every name."),
					asked->AsNumber().ToString());
				return false;
			}

			result.AddField(ibT("typeId"), ibDataValue::UInt((std::uint64_t)clsid));
		}

		if (name.IsEmpty()) {
			refusal = ibMcpText("No type named - give `name`, or `typeId` for the class id type_list "
				"answers with.");
			return false;
		}

		result.SetValue(ibT("name"), name);

		// ⭐⭐ ONE DOOR FOR BOTH REGISTRIES. The application's own types (`CatalogManager.Goods`,
		// `DocumentObject.GoodsReceipt`) live in the metadata's registry and the platform's in the value
		// registry — and the metadata answers for its own image and falls through to the value registry
		// itself (ibMetaData::GetAvailableCtor). So a name is asked where a script names it: the open
		// application, else the platform alone. A concrete reference exists only in the first.
		//
		// 🛑 TWO REGISTRIES, ONE VOCABULARY — and this verb used to answer out of one of them and
		// REFUSE the other. type_list lists the application's types because they are real names a
		// script writes, so asking the engine alone answered "not a type this platform knows" about a
		// name type_list had just given.
		//
		// ⚠ AND IT IS THE MANAGERS THAT MADE IT COST SOMETHING. `Catalogs.<name>` is where DATA IS
		// WRITTEN — CreateItem, CreateFolder, the finders — and the one verb that
		// exists to answer "what can this value do" refused precisely there. Measured 2026-09-09:
		// the way to find the item-creating verb (then `CreateElement`) was to guess `CreateItem`, be refused by the
		// runtime, and guess again. A vocabulary that cannot be asked is a vocabulary somebody
		// brings from another platform.
		const ibMetaData* const metaData =
			(activeMetaData != nullptr && activeMetaData->IsOpen()) ? activeMetaData : nullptr;
		const ibCtorAbstractType* const ctor = metaData != nullptr
			? metaData->GetAvailableCtor(name) : ibValue::GetAvailableCtor(name);

		if (ctor == nullptr) {
			refusal = ibString::Format(
				ibMcpText("'%s' is not a type this platform knows. Use type_list to see what is."), name);
			return false;
		}

		// WHETHER IT IS THE APPLICATION'S — asked of the application's registry, which answers for
		// its own types only. It says what kind of thing this is and who declares it, below.
		const ibCtorMetaValueType* const ownCtor =
			metaData != nullptr ? metaData->GetTypeCtor(ctor->GetClassType()) : nullptr;

		// BUILT BY ITS CTOR, the one that knows how — and not through the factory's door, whose Init()
		// runs an object's own code (a data object's Filling) for a question that only reads members.
		// HELD IN AN ibValue from the moment it exists: these are refcounted, and a bare pointer here is
		// the shape that has produced heap corruption in this tree before.
		ibValue value;
		try {
			value = ctor->CreateObject();
		}
		catch (...) {
			value = ibValue();   // a question about a type must not surface as an error
		}

		// ASKED OF THE HOLDER, not of what it holds: nothing was made when the holder itself is empty.
		// `Undefined` is a type too, and its ctor makes one — held, and GetType() reads through to
		// TYPE_EMPTY — while a characteristic of one type makes a plain value that is not held at all.
		if (value.m_typeClass == ibValueTypes::TYPE_EMPTY) {
			// ⭐ WHY, NOT JUST THAT. This used to say "cannot be built without arguments", which reads as
			// a limitation of this verb and sends a caller looking for the arguments. There are none.
			refusal = ownCtor != nullptr
				? ibString::Format(
					ibMcpText("'%s' is a type of this application, but one cannot be built to ask - it "
					  "exists only against the object that declares it. Read that object with "
					  "metadata_get, its fields with query_fields."), name)
				: ibString::Format(
					ibMcpText("'%s' has no empty form, so there is nothing to read members off. Either it "
					  "is a type CONSTRAINT - what a value is ALLOWED to be, like `Any` - and there was "
					  "never a value behind it; or it exists only against the thing that owns it (a "
					  "module unit, a row of a list), and one standing alone would answer about "
					  "nothing. If you are HOLDING one, ask what it offers where you got it: the "
					  "value's own members are in script_complete after a dot."), name);
			return false;
		}

		if (ownCtor != nullptr) {

			// ⭐⭐ AND THE CLASS ID SAYS MORE THAN "IT EXISTS" — it says WHAT KIND OF THING this is
			// and WHICH METAOBJECT declares it, and both are answers a caller otherwise infers from
			// the spelling of the name (Max, 2026-09-09: *"from the class id you can find out that
			// it is a reference, that it is a manager, that it is an object — and even pull out the
			// metadata that holds that reference"*).
			//
			// Inferring it from the name is exactly the habit this platform keeps refusing: a name
			// is text and a role is a fact the ctor already holds. `CatalogManager.Goods` is where
			// data is WRITTEN, `CatalogRef.Goods` is what a field HOLDS, `CatalogObject.Goods` is
			// what is edited and saved — three different vocabularies behind three similar words,
			// and the answer now says which one arrived.
			const auto roleWord = [](ibCtorObjectMetaType kind) -> const char* {
				switch (kind) {
				case ibCtorObjectMetaType::ibCtorObjectMetaType_Reference:     return "reference";
				case ibCtorObjectMetaType::ibCtorObjectMetaType_Manager:       return "manager";
				case ibCtorObjectMetaType::ibCtorObjectMetaType_Object:        return "object";
				case ibCtorObjectMetaType::ibCtorObjectMetaType_Selection:     return "selection";
				case ibCtorObjectMetaType::ibCtorObjectMetaType_TabularSection: return "tabularSection";
				// An empty word is no role. The test below sets one only when the word is not empty,
				// and a new word would be a contract the tool does not have.
				case ibCtorObjectMetaType::ibCtorObjectMetaType_TabularSection_String: return "";
				case ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet:     return "recordSet";
				case ibCtorObjectMetaType::ibCtorObjectMetaType_RecordSet_String: return "";
				case ibCtorObjectMetaType::ibCtorObjectMetaType_RecordKey:     return "recordKey";
				case ibCtorObjectMetaType::ibCtorObjectMetaType_RecordManager: return "recordManager";
				case ibCtorObjectMetaType::ibCtorObjectMetaType_Characteristic: return "characteristic";
				}
				return "";
			};

			if (const char* const role = roleWord(ownCtor->GetMetaTypeCtor()); *role != '\0')
				result.SetValue(ibT("role"), ibString::FromUTF8(role));

			// WHOSE IT IS — said by the one function that says an object, so the id, the name and
			// the kind read the same here as everywhere else.
			if (const ibValueMetaObject* const owner = ownCtor->GetMetaObject()) {
				std::shared_ptr<ibDataNode> declaredBy = std::make_shared<ibDataNode>();
				ibMcpSayObject(owner, *declaredBy);
				result.AddField(ibT("declaredBy"), ibDataValue::Child(declaredBy));
			}
		}

		std::vector<ibDataValue> methods;
		for (long i = 0; i < value.GetNMethods(); i++) {

			// The same scope filter the editor applies after a dot, to methods as to properties.
			if (value.IsMethodScoped(i))
				continue;
			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("name"), value.GetMethodName(i));

			// THE CALL FORM the platform itself would show — the one place a
			// caller learns what the arguments MEAN, since the table keeps their
			// count but not their names.
			const ibString helper = value.GetMethodHelper(i);
			if (!helper.IsEmpty())
				entry->SetValue(ibT("signature"), helper);

			entry->AddField(ibT("parameters"), ibDataValue::Int((std::int64_t)value.GetNParams(i)));
			// Function or procedure — not cosmetic: calling a procedure where a
			// value is expected is a compile error, and the two are told apart
			// only here.
			entry->AddField(ibT("returnsValue"), ibDataValue::Bool(value.HasRetVal(i)));

			methods.push_back(ibDataValue::Child(entry));
		}

		std::vector<ibDataValue> properties;
		for (long i = 0; i < value.GetNProps(); i++) {
			if (value.IsPropScoped(i))
				continue;
			properties.push_back(ibDataValue::String(value.GetPropName(i)));
		}

		result.SetValue(ibT("name"), name);
		result.AddField(ibT("methods"), ibDataValue::Array(methods));
		result.AddField(ibT("properties"), ibDataValue::Array(properties));
		return true;
	}
};

MCP_TOOL_REGISTER(ibMcpToolTypeMembers);

//---------------------------------------------------------------------------
// linq_methods
//---------------------------------------------------------------------------
//
// THE PIPELINE VOCABULARY. A query can be written as a chain over a source
// rather than as text, and the operations that chain admits are a closed set
// the engine already keeps — with a one-line description each, written for the
// editor's tooltip (ibValue::GetLinqMethodTable).
//
// It is answered from that table and not from a list here, for the usual
// reason: an operation added to the engine appears in this answer with nothing
// edited, and one removed stops being offered.
//
class ibMcpToolLinqMethods : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("linq_methods"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("looking at the collection operations");
	}

	// The words somebody looks for this with — see ibMcpToolScriptQuery::GetSearchText, where the
	// measurement is written down. This is the door a query is WRITTEN at, so it answers to the
	// words for writing one, in both languages the product is used in.
	ibString GetSearchText() const override
	{
		// ⚠ MATCHED WHOLE, so the FORMS a caller types are listed rather than one stem — `folding`
		// does not find `fold`. And the words are the ones a question arrives in: somebody asks
		// about a value table or an array, not about "a collection".
		return ibT("linq query queries lambda callback clause clauses keywords "
			"write a query how to write fold folding roll up group grouping sort sorting "
			"filter filtering join joining array value table structure tabular section in memory "
			"row level access restrict RLS");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("HOW A QUERY IS WRITTEN HERE, in all three of its forms. `methods` - the "
			"pipeline operations a chain over a source may use (Where, Select, GroupBy, Join and "
			"the rest), each with one line saying what it does. `clauses` - the written form, "
			"`from x in src ... select ...`, clause by clause in the order they are read. "
			"`restrict` - the access-policy form, which is a query that narrows another one.\n\n"
			"Reach for it before writing a query rather than after: this is the whole vocabulary, "
			"and anything not in it is not part of the language. `script_query` is the other half - "
			"it takes a query you have written APART and says what the compiler made of it.\n\n"
			"WHICH OF THE TWO FORMS THE JOB WANTS, because they are not alternatives:\n"
			"  * A QUERY IS A FULL WAY TO ASK THE BASE, not a convenience on top of one. "
			"`Data.<collection>.<name>` is a source like any other, and the answer is an ordinary "
			"value table - so a query REPLACES a written query rather than decorating it. What it "
			"can do that a written one cannot is JOIN THE BASE TO WHAT IS ALREADY IN MEMORY: an "
			"array, a value table, a document's tabular section stand beside a catalog in the same "
			"`from`/`join`, and the answer comes back as a table you go on working with. Norms in "
			"memory, items in the base, matched on the code, one line - measured 2026-09-08 on a "
			"live base. That is the case it is best at, and the one a written query cannot serve at "
			"all.\n"
			"    THE TWO COMBINE rather than compete. A written query is heavy - its own text, its "
			"own object, parameters set one by one - and worth that weight when the DATABASE should "
			"do the work: a balance, a slice as of a date, a period total. It hands back a value "
			"table, and from there this is the lighter instrument: fold, sort, group, splice a "
			"second source in, a line at a time, INSIDE the code that needs the answer. Take the "
			"rows with the one, shape them with the other.\n"
			"  * A QUERY (`from ... select ...`) is for MIXING TABLES and folding them where they "
			"already are. The job it replaces is the familiar one: read a table, roll it up, read "
			"another, roll that up, match them by hand - several passes and a page of code. Here "
			"the same thing is one line, and the folds (`group ... into`, `join ... on ... equals`, "
			"`orderby`, `take`) are written where they are meant rather than assembled. Reach for "
			"it whenever data from more than one place has to meet, or whenever a roll-up would "
			"otherwise be spelled as a loop over rows.\n"
			"  * A RESTRICTION (`restrict s in Source ...`) is not a general tool at all: it is "
			"ROW-LEVEL SECURITY and nothing else. It lives in an access-policy handler, takes the "
			"query somebody else is about to run, and narrows it - typically by joining a table of "
			"rights. Written anywhere else it is the wrong shape; needed there, nothing else will "
			"do.\n\n"
			"AND EACH HAS TWO SPELLINGS - THE SHORT ONE FIRST (Max, 2026-12-17). The written form is the "
			"short one and the one to write: `from x in src where x.Qty > 0 select x`, "
			"`Source = restrict s in Source where s.Company == company;`. The method chain - "
			"`src.Where(Function(x) { return x.Qty > 0; })`, `Source = Source.Where(...)` - is the SAME "
			"query, folded into the same SQL; it is for a condition that arrives as a FUNCTION - passed "
			"in, built elsewhere, chosen while running - where there is no clause to write it in. A chain "
			"of lambdas where a clause would do is the long way to the same query.\n\n"
			"THE DOORS AROUND THEM, in the order a job uses them: `linq_methods` (this one - the "
			"vocabulary and the clause order), `script_check` (does it compile), `script_query` "
			"(what the compiler UNDERSTOOD - the bindings, their origin, the columns, where the "
			"parse stopped), `script_complete` (what may be written at a caret, including the "
			"clause keywords that position admits), `code_run` (run it against the live base), and "
			"`role_restrict` for composing a restriction into a role's handler.\n\n"
			"FOUR THINGS THAT COST A RUN TO FIND OUT (measured 2026-09-08 against a live base):\n"
			"  * WHAT A QUERY ANSWERS WITH IS DECIDED BY ITS `select`, as in C#. `select { Name = ... }` "
			"and `group` answer a TABLE (`ValueTable`, rows `ValueTableRow`, the columns named there); "
			"`select x`, `select x * 2` or no select answer the values themselves - an Array of plain "
			"values, or a table of their properties when they are rows or objects. `Count()`, `[i]` "
			"and `foreach` work on both; `First()` does not - neither has such a method.\n"
			"  * PUT THE ANSWER IN A VARIABLE BEFORE ASKING IT ANYTHING. A parenthesised expression "
			"cannot be continued with a dot: `(from ... ).Count()` does not compile, while "
			"`var q = from ... ; q.Count()` does.\n"
			"  * A FUNCTION HELD IN A FIELD OR AN ELEMENT IS CALLED THROUGH A VARIABLE. `s.f(1)` "
			"and `a[0](1)` do not compile - `var g = s.f; g(1)` does. (`s.f` is a Function; it is "
			"the CALL written in place that the grammar refuses.)\n"
			"  * A VALUE TABLE'S COLUMN IS A STRING UNLESS ITS TYPE IS GIVEN: "
			"`AddColumn(\"Q\", Type(\"Number\"))`. Left to the default, `r.Q > 3` compares a string "
			"with a number and quietly matches nothing.\n\n"
			"BUILDING ONE YOURSELF, END TO END - there is a road for this and it needs no new verb:\n"
			"  1. this tool for the vocabulary, the clause order and which form the job wants;\n"
			"  2. write the query IN KEYWORDS (shorter than the chain, and no lambda per verb);\n"
			"  3. `script_check` - does it compile (the verdict is about YOUR text; an application "
			"module that is mid-edit reports separately, under `inTheApplication`);\n"
			"  4. `script_query` - what the compiler UNDERSTOOD: the bindings and where each came "
			"from, the columns the answer will have, whether it groups or orders, and how far the "
			"parse got. Compare that against what you meant - a query that reads correctly and "
			"binds the wrong thing is caught HERE, not by running it;\n"
			"  5. `code_run` to run it against the live base, `module_patch` / `module_write` to put "
			"it into a module.\n"
			"A RESTRICTION IS COMPOSED THE SAME WAY, with one door more: `role_restrict` writes the "
			"whole access handler around the clauses you give it (role, where, joins, alias, "
			"operation) and hands it back without installing it.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = {  };
		return s_arguments;
	}

	bool Call(const ibDataNode& /*params*/, ibDataNode& result, ibString& /*refusal*/) const override
	{
		std::vector<ibDataValue> methods;

		for (const ibValue::ibLinqMethodInfo& info : ibValue::GetLinqMethodTable()) {

			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("name"), ibString(info.name));
			entry->SetValue(ibT("does"), ibString(info.helper));

			methods.push_back(ibDataValue::Child(entry));
		}

		result.AddField(ibT("methods"), ibDataValue::Array(methods));

		// ⭐⭐ …AND THE WRITTEN FORM, WHICH THE CHAIN VOCABULARY DOES NOT DESCRIBE. A verb list says
		// what operations exist; it does not say that a query OPENS with `from`, that a `join` owes
		// an `on … equals …`, or that `group … into` starts a second half. That is a shape, and
		// somebody writing one needs the shape before the vocabulary.
		//
		// 🛑 THE WORDS ARE ASKED OF THE TRANSLATOR, never typed here. `ibTranslateCode::GetKeyWord`
		// spells them off the one table the parser itself indexes (translateCode.cpp,
		// s_listKeyWord), so a keyword renamed there is renamed in this answer and a scheme that
		// no longer parses cannot be handed out.
		const auto word = [](int key) { return ibTranslateCode::GetKeyWord(key); };

		const auto clause = [](const ibString& form, const ibString& does) {
			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("form"), form);
			entry->SetValue(ibT("does"), does);
			return ibDataValue::Child(entry);
		};

		std::vector<ibDataValue> clauses;
		clauses.push_back(clause(
			word(KEY_FROM) + ibT(" <name> ") + word(KEY_IN) + ibT(" <source>"),
			ibMcpText("Opens the query and binds a name to one row of the source. Required, and it "
				"comes first. Written again inside the query it nests: every row of the second "
				"source is visited for every row of the first.")));
		clauses.push_back(clause(
			word(KEY_VAR) + ibT(" <name> = <expr>"),
			ibMcpText("Names a value worked out per row, so the rest of the query can read it "
				"without repeating the expression.")));
		clauses.push_back(clause(
			word(KEY_JOIN) + ibT(" <name> ") + word(KEY_IN) + ibT(" <source> ")
				+ word(KEY_ON) + ibT(" <key> ") + word(KEY_EQUALS) + ibT(" <key>"),
			ibMcpText("Matches rows of a second source by a key. The left key reads the rows bound "
				"above it, the right key reads the row this clause is binding. A row with no match "
				"contributes nothing; a key matching several rows contributes one result row each.")));
		clauses.push_back(clause(
			word(KEY_WHERE) + ibT(" <condition>"),
			ibMcpText("Keeps the rows the condition holds for. Written before any projection it is "
				"offered to the source itself, which then filters where the data is.")));
		clauses.push_back(clause(
			word(KEY_LOCK) + ibT(" [") + word(KEY_SHARED) + ibT("]"),
			ibMcpText("Holds the source's records before a row is read, until the transaction ends: "
				"keyed by the `where` written right before it (a field equal to a value keys it, "
				"the rest of the condition narrows nothing), the whole table when none is. A `where` after it only filters. Inside a transaction "
				"only, over a table of the base, in a query with one `from` and no `join` - a query's "
				"LOCK says what a join locks.")));
		clauses.push_back(clause(
			word(KEY_GROUP) + ibT(" <expr> ") + word(KEY_BY) + ibT(" <key> [")
				+ word(KEY_INTO) + ibT(" <name>]"),
			ibMcpText("Collects rows under a key. Without `into` the grouping ENDS the query and it "
				"answers with the groups - no clause may follow, `select` included. With it, the "
				"name is bound to one group at a time and the query goes on: the clauses after it "
				"read `<name>.Key` and `<name>.Values`. So a grouped query that projects wants "
				"`into`: `group o by o.Unit select {...}` is refused by the compiler, which says so by "
				"name. Several keys are made into one value, which groups by its contents: "
				"`by New Structure(\"Unit, Store\", o.Unit, o.Store)`, read back as `<name>.Key.Unit`. "
				"A total over a group is its Values' aggregate: `<name>.Values.Sum()` over the one "
				"field the group keeps (`group o.Amount by ...`), `<name>.Values.Count()`.")));
		clauses.push_back(clause(
			word(KEY_ORDERBY) + ibT(" <expr> [") + word(KEY_ASCENDING) + ibT("|") + word(KEY_DESCENDING)
				+ ibT("][, <expr> [") + word(KEY_ASCENDING) + ibT("|") + word(KEY_DESCENDING) + ibT("]...]"),
			ibMcpText("Orders the answer by values worked out per row. SEVERAL KEYS, comma-separated, "
				"in the order they decide: `orderby Warehouse, Item` sorts by warehouse and, within "
				"each, by item. EACH KEY HAS ITS OWN DIRECTION, written after it; a key that names "
				"none runs ascending: `orderby Warehouse, Date descending, Item` - by warehouse, "
				"within each the latest date first, and within a date by item.")));
		clauses.push_back(clause(
			word(KEY_SKIP) + ibT(" <n> / ") + word(KEY_TAKE) + ibT(" <n>"),
			ibMcpText("A window over what survived.")));
		clauses.push_back(clause(
			word(KEY_SELECT) + ibT(" <expr>   |   ") + word(KEY_SELECT)
				+ ibT(" { <name> = <expr>, ... }"),
			ibMcpText("What each surviving row becomes. Only the braced form NAMES COLUMNS, and the "
				"answer is then a table of them; a single expression - or no select - answers with "
				"the values themselves, as C#'s `select x` does: an Array of plain values, a table of "
				"their properties when they have any.")));
		clauses.push_back(clause(
			word(KEY_DISTINCT),
			ibMcpText("Drops repeats: it compares rows by their content, so two projected rows "
				"with the same fields are one.")));

		result.AddField(ibT("clauses"), ibDataValue::Array(clauses));

		// ⭐⭐ THE ORDER IS SHOWN ONCE, AS A QUERY — not asserted clause by clause. Each entry above
		// says what its own word MEANS, which is a fact about that word; where it may stand is a
		// fact about the GRAMMAR, and the grammar lives in the compiler. Said twice it drifts, and
		// it did: `distinct` was listed beside skip/take, which put it before `select` in every
		// example built from this list — written there the query does not compile, and that one
		// line was the only thing that made a query written from scratch fail (measured
		// 2026-09-08, 6 of 7 otherwise correct first time).
		//
		// One line that COMPILES is the cheapest thing that cannot drift silently: it is checkable
		// by script_check in a second, where prose about positions is not.
		result.SetValue(ibT("order"),
			word(KEY_FROM) + ibT(" <row> ") + word(KEY_IN) + ibT(" <source>")
			+ ibT("  ") + word(KEY_JOIN) + ibT(" <row> ") + word(KEY_IN) + ibT(" <source> ")
				+ word(KEY_ON) + ibT(" <key> ") + word(KEY_EQUALS) + ibT(" <key>")
			+ ibT("  ") + word(KEY_WHERE) + ibT(" <cond>")
			+ ibT("  ") + word(KEY_GROUP) + ibT(" <row> ") + word(KEY_BY) + ibT(" <key> ")
				+ word(KEY_INTO) + ibT(" <group>")
			+ ibT("  ") + word(KEY_ORDERBY) + ibT(" <key> [") + word(KEY_DESCENDING) + ibT("][, <key> [")
				+ word(KEY_DESCENDING) + ibT("]...]")
			+ ibT("  ") + word(KEY_SKIP) + ibT(" <n>  ") + word(KEY_TAKE) + ibT(" <n>")
			+ ibT("  ") + word(KEY_SELECT) + ibT(" { <name> = <expr>, ... }")
			+ ibT("  ") + word(KEY_DISTINCT));

		// ⭐ THE ACCESS-POLICY FORM — a query whose whole job is to narrow another one. It is stated
		// separately because it is not something a query CONTAINS: it takes a source that is already
		// a query and hands back the same query with the joins and the filter folded into it, so it
		// is written where a policy is written and read wherever that source is read.
		std::vector<ibDataValue> restrictForm;
		restrictForm.push_back(clause(
			word(KEY_RESTRICT) + ibT(" <name> ") + word(KEY_IN) + ibT(" <source>"),
			ibMcpText("Opens it and binds a name to one row of the query being narrowed.")));
		restrictForm.push_back(clause(
			word(KEY_JOIN) + ibT(" <name> ") + word(KEY_IN) + ibT(" <table> ")
				+ word(KEY_ON) + ibT(" <condition>"),
			ibMcpText("Brings a second table in on a condition over the two names - a rights table, "
				"typically. May be written more than once.")));
		restrictForm.push_back(clause(
			word(KEY_WHERE) + ibT(" <condition>"),
			ibMcpText("The condition the remaining rows must hold. Folded into the source query, "
				"so it travels to the database with it rather than filtering afterwards.")));

		result.AddField(ibT("restrict"), ibDataValue::Array(restrictForm));
		return true;
	}
};

MCP_TOOL_REGISTER(ibMcpToolLinqMethods);
