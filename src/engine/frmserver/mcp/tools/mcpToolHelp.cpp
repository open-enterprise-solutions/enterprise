////////////////////////////////////////////////////////////////////////////
//	Description : the syntax-helper tools — what this language actually offers
////////////////////////////////////////////////////////////////////////////
//
// WHY THIS MATTERS MORE THAN IT LOOKS. The script language here exists nowhere
// else, so a caller generating code has nothing to go on but guesswork — and
// guesswork is only caught by script_check, after the fact. The corpus is the
// answer BEFORE the fact: signatures, parameters, return values, worked
// examples, and which runtimes an entry is even valid in.
//
// ⭐ IT IS THE SYNTAX HELPER AND NOTHING ELSE — the same corpus the studio shows beside the
// editor. What an APPLICATION holds is metadata_tree / metadata_get / query_fields; how something
// is USUALLY BUILT here is pattern_read. Those three questions look alike and are not, and a verb
// that answers all of them teaches a caller to ask the wrong one.
//
// ⚠ NO DUMP, DELIBERATELY. A corpus is thousands of entries; a verb that
// returned all of them would spend a caller's whole context on a list it has to
// read past. Search answers ONE LINE per entry — enough to choose — and get
// answers one entry in full.
//
////////////////////////////////////////////////////////////////////////////

#include <algorithm>

#include "frmserver/mcp/mcpTool.h"

#include "backend/appData.h"
#include "backend/metaCollection/metaIntrospect.h"   // ibApplicationWritesInWords — the dialect this application uses
#include "backend/metadataApplication.h"
#include "core/syntaxHelper/helpCorpus.h"
#include "core/syntaxHelper/helpEntry.h"
#include "core/syntaxHelper/helpService.h"

namespace {

// The helper window already draws this distinction; a tool that ignored it
// would hand back the other dialect's spelling — code that reads correctly and
// does not compile, which is the worst kind of wrong answer to give something
// that cannot tell.
bool WritesInWords() { return ibApplicationWritesInWords(activeMetaData); }

// The id grammar already carries the kind as a prefix ("fn.Message"), but a
// caller should not have to parse an id to learn what it is holding: the
// classification is answered outright.
ibString KindWord(ibHelpKind kind)
{
	switch (kind) {
	case ibHelpKind::kKeyword:             return ibT("keyword");
	case ibHelpKind::kSystemFunction:      return ibT("function");
	case ibHelpKind::kSystemConstant:      return ibT("constant");
	case ibHelpKind::kSystemEnum:          return ibT("enumValue");
	case ibHelpKind::kMetaObjectType:      return ibT("metaObject");
	case ibHelpKind::kMetaObjectAttribute: return ibT("attribute");
	case ibHelpKind::kMetaObjectMethod:    return ibT("method");
	case ibHelpKind::kPrimitiveType:       return ibT("primitiveType");
	case ibHelpKind::kCollection:          return ibT("collection");
	case ibHelpKind::kEvent:               return ibT("event");
	case ibHelpKind::kOperator:            return ibT("operator");
	// The member kinds, and the two globals beside them. Until 2026-09-22 the loader had no word
	// for any of these and handed them over as kKeyword, so every property and method of every
	// class answered `help_read` with "keyword" — the one classification that is never true of a
	// member. The words differ from the metaobject ones on purpose: "attribute" and "method"
	// there are about an APPLICATION's object, these are about a platform class.
	case ibHelpKind::kProperty:            return ibT("property");
	case ibHelpKind::kMethod:              return ibT("classMethod");
	case ibHelpKind::kProcedure:           return ibT("classProcedure");
	case ibHelpKind::kSystemProcedure:     return ibT("procedure");
	case ibHelpKind::kEnumType:            return ibT("enumType");
	}

	return ibT("unknown");
}

std::shared_ptr<const ibHelpCorpus> Corpus(ibString& refusal)
{
	ibHelpService* service = ibApplicationInstance::GetHelpService();
	if (service == nullptr) {
		refusal = ibMcpText("The syntax helper is not loaded in this process.");
		return nullptr;
	}

	// Never null by contract — a total load failure publishes an EMPTY corpus
	// whose errors are readable, rather than nothing at all.
	std::shared_ptr<const ibHelpCorpus> corpus = service->GetCorpus();
	if (corpus && corpus->EntryCount() == 0) {
		refusal = ibMcpText("The syntax helper corpus is empty - nothing was loaded for this locale.");
		return nullptr;
	}

	return corpus;
}

// ONE LINE PER ENTRY: what a caller needs to pick one, and nothing it would
// have to read past.
ibDataValue Brief(const ibHelpEntry& entry)
{
	std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();

	node->SetValue(ibT("id"), entry.id);
	node->SetValue(ibT("name"), entry.nameLocal);
	node->SetValue(ibT("nameEn"), entry.nameEn);
	node->SetValue(ibT("kind"), KindWord(entry.kind));

	if (!entry.signature.IsEmpty())
		node->SetValue(ibT("signature"), entry.signature);

	// Whose documentation this is. A platform entry describes the engine; one
	// from the application describes what somebody built here, and a caller
	// weighing an answer wants to know which.
	node->AddField(ibT("fromApplication"), ibDataValue::Bool(entry.fromApplication));

	return ibDataValue::Child(node);
}

// THE NAMES THE CORPUS DOES NOT WRITE UP: what a script builds (Array, Structure), the platform's enumerations
// (AccumulationRecordType), what it hands out (QueryResult). They are declared in the registry, so they are asked of it,
// and nothing is kept: a second copy here could disagree with the first. One the search already answered with its article
// is left out.
std::vector<ibDataValue> Types(const ibString& query, const std::vector<const ibHelpEntry*>& written)
{
	std::vector<ibDataValue> registered;
	ibMcpLanguageTypes(query, registered);

	std::vector<ibDataValue> types;
	for (const ibDataValue& type : registered) {
		const auto row = type.AsChild();
		if (!row)
			continue;
		const ibString name = row->GetValue<ibString>(ibT("name"));
		const bool hasArticle = std::any_of(written.begin(), written.end(), [&name](const ibHelpEntry* entry) {
			return entry != nullptr && entry->nameEn == name;
		});
		if (!hasArticle)
			types.push_back(type);
	}
	return types;
}

using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgQuery()
{
	static const ibArg s_a(ibT("query"), ibArg::Kind::Text,
		ibMcpText("What to look for. Matched as a name prefix first; if nothing starts with it, "
			  "as a token across names and signatures."), /*required*/ true);
	return s_a;
}

const ibArg& ArgLimit()
{
	static const ibArg s_a(ibT("limit"), ibArg::Kind::Whole,
		ibMcpText("How many at most. Defaults to 40 - a search that answers more than that is a "
			  "search that should have been narrower."));
	return s_a;
}

const ibArg& ArgId()
{
	static const ibArg s_a(ibT("id"), ibArg::Kind::Text,
		ibMcpText("The entry's id, as syntax_search returned it - for example 'fn.Message' or "
			  "'meth.Catalog.Goods.Write'."), /*required*/ true);
	return s_a;
}

} // namespace

//---------------------------------------------------------------------------
// syntax_search
//---------------------------------------------------------------------------
class ibMcpToolHelpSearch : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("syntax_search"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("looking up '%s' in the help"),
			ArgQuery().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("THE SYNTAX HELPER, asked by name instead of by cursor: the LANGUAGE - built-in "
			"functions, keywords, types, collections, events, operators - with one line each; "
			"syntax_get gives the full entry. Ask here before writing a name you are not certain "
			"of.\nEvery answer also names the GUIDES (`guide.`) - short articles on what the "
			"language offers rather than what a name is called, the query language among them. "
			"Read them once before writing much code: they cover ground a name search cannot, "
			"because you have to know a thing exists to search for it.\nThe types and enumerations "
			"of the platform that have no article come back as `types`: syntax_get with the name "
			"says what one offers.\nIT IS NOT A SEARCH OVER "
			"THE APPLICATION, and does not pretend to be: what an "
			"object holds is answered by metadata_tree / metadata_get, its fields by query_fields, "
			"and how something is USUALLY BUILT here by pattern_read.");
	}

	// ⭐⭐ AND THE CORPUS ANSWERS WHEN IT IS NOT ASKED, which is the only way a caller learns of a
	// name it does not know exists. mcp_search already gathers PLACES from whatever carries a body
	// of text, and the once-per-family reminder in the server asks the same question of everything
	// registered - but only the pattern corpus was answering, so a caller working on a template was
	// pointed at how a blank is cut and never at `SpreadsheetDocument`, `GetArea` or `Parameters`.
	//
	// The language is a body of text like any other. Answering here costs one search and makes the
	// difference between "there is craft written about this" and "there are also WORDS for it".
	//
	void FindInside(const ibString& query, std::vector<ibDataValue>& places) const override
	{
		if (query.IsEmpty())
			return;

		// A HANDFUL. This is a hint riding somebody else's answer, not a search they asked for -
		// a common word answers from dozens of entries, and that list arriving unbidden is noise.
		// Whoever wants all of them asks syntax_search, which is what the hint says to do.
		size_t taken = 0;

		std::vector<const ibHelpEntry*> found;
		ibString unused;
		std::shared_ptr<const ibHelpCorpus> corpus = Corpus(unused);
		if (corpus) {
			// The same two searches, in the same order and for the same reason: somebody who typed most
			// of a name means that name, and falling straight to tokens buries it.
			found = corpus->SearchPrefix(query);
			if (found.empty())
				found = corpus->SearchText(query);

			for (const ibHelpEntry* entry : found) {

				if (entry == nullptr)
					continue;
				if (taken == 4)
					return;
				++taken;

				std::shared_ptr<ibDataNode> hit = std::make_shared<ibDataNode>();
				hit->SetValue(ibT("syntax"), entry->id);
				hit->SetValue(ibT("name"), entry->nameLocal);
				hit->SetValue(ibT("kind"), KindWord(entry->kind));

				if (!entry->signature.IsEmpty())
					hit->SetValue(ibT("signature"), entry->signature);

				places.push_back(ibDataValue::Child(hit));
			}
		}

		// No `id` on the hit: a place with one is an object of this application (mcp_search), and a type's is a
		// class id.
		for (const ibDataValue& type : Types(query, found)) {
			if (taken == 4)
				return;
			const auto row = type.AsChild();
			if (!row)
				continue;
			++taken;

			std::shared_ptr<ibDataNode> hit = std::make_shared<ibDataNode>();
			hit->SetValue(ibT("type"), row->GetValue<ibString>(ibT("name")));
			hit->SetValue(ibT("kind"), row->GetValue<ibString>(ibT("kind")));

			places.push_back(ibDataValue::Child(hit));
		}
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgQuery(), ArgLimit() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		std::shared_ptr<const ibHelpCorpus> corpus = Corpus(refusal);
		if (!corpus)
			return false;

		const ibString query = ArgQuery().Text(params);
		if (query.IsEmpty()) {
			refusal = ibMcpText("Nothing to look for.");
			return false;
		}

		std::int32_t limit = 40;
		params.GetValue(ibT("limit"), limit);
		if (limit <= 0)
			limit = 40;

		// PREFIX FIRST, then tokens. Somebody who typed most of a name means that
		// name; falling straight to a token search would bury it under everything
		// that merely mentions it.
		std::vector<const ibHelpEntry*> found = corpus->SearchPrefix(query);
		if (found.empty())
			found = corpus->SearchText(query);

		std::vector<ibDataValue> entries;
		for (const ibHelpEntry* entry : found) {
			if ((std::int32_t)entries.size() >= limit)
				break;
			if (entry != nullptr)
				entries.push_back(Brief(*entry));
		}

		result.AddField(ibT("found"), ibDataValue::Int((std::int64_t)found.size()));
		result.AddField(ibT("entries"), ibDataValue::Array(entries));

		std::vector<ibDataValue> types = Types(query, found);
		if ((std::int32_t)types.size() > limit)
			types.resize(limit);
		if (!types.empty())
			result.AddField(ibT("types"), ibDataValue::Array(types));

		// ⭐ THIS IS THE SYNTAX HELPER, AND ONLY THAT — the same corpus the studio shows beside the
		// editor: how the LANGUAGE is written. It briefly also answered names out of the open
		// application, and that was a mixing of two different questions: what an application
		// HOLDS is metadata_tree / metadata_get / query_fields, and how things are USUALLY BUILT is
		// pattern_read, which is the reference of the trade. A search that answers all three teaches
		// a caller to ask the wrong one of them.
		//
		// So a miss says where the other two live, rather than looking like a platform with no such
		// word in it.
		if (entries.empty() && types.empty())
			result.SetValue(ibT("nothing"),
				ibMcpText("Nothing in the syntax helper by that name. This is the LANGUAGE reference - "
				  "functions, keywords, types. For what THIS application holds ask metadata_tree / "
				  "metadata_get / query_fields; for how such a thing is usually built, pattern_read."));

		// The corpus's own digest. A caller that caches answers can tell whether
		// what it remembers is still what the platform would say.
		result.SetValue(ibT("corpus"), corpus->Fingerprint());

		// Answered on the FIRST call, not only in syntax_get: a caller that is
		// about to write code needs to know which dialect it is writing in
		// before it has looked anything up in full.
		result.SetValue(ibT("syntaxMode"), ibString(WritesInWords() ? ibT("words") : ibT("braces")));

		// THE SAME REASON, ONE STEP FURTHER — and it is a different question from
		// the one asked. A search answers "what is this called"; it cannot answer
		// "what does this language OFFER", and a caller who does not know that a
		// query language exists never types a word that would find it. It writes
		// a loop. So the guides — there are two, and they are cheap — are named on
		// every search, the way the dialect is: not as an answer, as the thing you
		// would have had to already know in order to ask.
		std::vector<ibDataValue> guides;
		for (const ibHelpEntry* entry : corpus->AllEntries()) {
			if (entry == nullptr || !entry->id.StartsWith(ibT("guide.")))
				continue;
			std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
			node->SetValue(ibT("id"), entry->id);
			node->SetValue(ibT("name"), entry->nameLocal);
			guides.push_back(ibDataValue::Child(node));
		}
		if (!guides.empty())
			result.AddField(ibT("guides"), ibDataValue::Array(guides));

		return true;
	}
};

MCP_TOOL_REGISTER(ibMcpToolHelpSearch);

//---------------------------------------------------------------------------
// syntax_get
//---------------------------------------------------------------------------
class ibMcpToolHelpGet : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("syntax_get"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("reading a help article");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("One entry of the SYNTAX HELPER in full: signature, parameters, what it returns, "
			"both syntax forms, worked examples, and which runtimes it is valid in; of a type - its "
			"`members` too, a line each. Ids come from "
			"syntax_search - the language ones (`kw.`, `fn.`, `cls.`, `guide.`) - and a name from its "
			"`types` answers with what that type offers. An object of the application has no "
			"article here; it is read with metadata_get.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgId() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		std::shared_ptr<const ibHelpCorpus> corpus = Corpus(refusal);
		if (!corpus)
			return false;

		const ibString id = ArgId().Text(params);
		const ibHelpEntry* entry = corpus->FindById(id);
		if (entry == nullptr) {

			// ⭐ AN ID FROM THE APPLICATION HALF OF syntax_search LANDS HERE, and "no such entry" is
			// a true sentence that teaches the caller nothing: `Document.GoodsReceipt` was just
			// handed to them BY syntax_search, marked `fromApplication` with the verb to read it
			// beside it. There is no article to fetch — objects are read with the metadata verbs —
			// so say that, with the id those verbs take, instead of sending them back to the search
			// that already answered.
			const ibString objectName = id.AfterLast(ibT('.'));

			if (!objectName.IsEmpty() && activeMetaData != nullptr && activeMetaData->IsOpen()) {
				if (const ibValueMetaObject* object =
						activeMetaData->FindAnyObjectByFilter<ibValueMetaObject>(objectName)) {

					refusal = ibString::Format(
						ibMcpText("'%s' is an object of this application, not an article - it has no "
						  "help text of its own. Read it with metadata_get {id: %lld}, its fields with "
						  "query_fields."), id, static_cast<long long>(object->GetAppMetaId()));
					return false;
				}
			}

			// A NAME FROM `types`: an article's id carries a dot, a type's name does not. It has no article, and what
			// it offers is the answer, or why it cannot be asked.
			const ibMcpTool* typeMembers = id.Contains(ibT(".")) ? nullptr : ibFindMcpTool(ibT("type_members"));
			if (typeMembers != nullptr) {
				ibDataNode asked;
				asked.SetValue(ibT("name"), id);
				return typeMembers->Call(asked, result, refusal);
			}

			refusal = ibString::Format(
				ibMcpText("No help entry has the id '%s'. Use syntax_search to find one."), id);
			return false;
		}

		result.SetValue(ibT("id"), entry->id);
		result.SetValue(ibT("name"), entry->nameLocal);
		result.SetValue(ibT("nameEn"), entry->nameEn);
		result.SetValue(ibT("kind"), KindWord(entry->kind));

		// The runtime class the article is about, named by the REGISTRY from the article's hidden class id
		// (helpEntry.h) - the name `New` takes, whatever the article is called in this locale.
		if (entry->classId != 0)
			result.SetValue(ibT("class"), ibValue::GetNameObjectFromId(entry->classId));

		if (!entry->signature.IsEmpty())   result.SetValue(ibT("signature"), entry->signature);
		if (!entry->description.IsEmpty()) result.SetValue(ibT("description"), entry->description);
		if (!entry->parameters.IsEmpty())  result.SetValue(ibT("parameters"), entry->parameters);
		if (!entry->returnDescr.IsEmpty()) result.SetValue(ibT("returns"), entry->returnDescr);

		// ⚠ TWO SYNTAX FORMS, AND THE APPLICATION DECIDES WHICH IS RIGHT. The
		// same entry carries a C-style spelling and a word-style one; handing
		// back the other dialect's produces code that reads correctly and does
		// not compile. So `syntax` and `example` are THIS application's form —
		// what to write — and the other one is offered beside it, named, for a
		// caller that is reading someone else's module rather than writing.
		const bool words = WritesInWords();

		const ibString& syntaxHere  = words ? entry->syntaxBlockVes : entry->syntaxBlock;
		const ibString& syntaxOther = words ? entry->syntaxBlock    : entry->syntaxBlockVes;
		const ibString& exampleHere  = words ? entry->exampleVes : entry->example;
		const ibString& exampleOther = words ? entry->example    : entry->exampleVes;

		result.SetValue(ibT("syntaxMode"), ibString(words ? ibT("words") : ibT("braces")));

		if (!syntaxHere.IsEmpty())   result.SetValue(ibT("syntax"), syntaxHere);
		if (!exampleHere.IsEmpty())  result.SetValue(ibT("example"), exampleHere);
		if (!syntaxOther.IsEmpty())  result.SetValue(ibT("syntaxOtherMode"), syntaxOther);
		if (!exampleOther.IsEmpty()) result.SetValue(ibT("exampleOtherMode"), exampleOther);

		// ⚠ An entry with only ONE form (operators, directives) leaves `syntax`
		// empty when that one form belongs to the other dialect — said here
		// rather than left for a caller to notice, because an absent field reads
		// as "nothing to say" and this means the opposite.
		if (syntaxHere.IsEmpty() && !syntaxOther.IsEmpty())
			result.SetValue(ibT("syntaxNote"),
				ibMcpText("This entry is written down only in the other syntax form."));

		// WHERE IT IS VALID AT ALL. "Works in appserver, not in the studio" is
		// the class of mistake that costs a run to discover.
		if (!entry->availability.IsEmpty())
			result.SetValue(ibT("availability"), entry->availability);

		// ⭐ WHAT THE TYPE OFFERS, a line each: an article of a class says what the class is, and its members have articles of their own
		// under its id (`cls.Array.Remove`). Not named here, they were found by nobody who did not know them: an assistant read
		// `cls.Array`, saw no verb that takes an element away, and copied one out of finished code (2026-12-31).
		std::vector<ibDataValue> members;
		const ibString prefix = entry->id + ibT(".");
		for (const ibHelpEntry* member : corpus->AllEntries())
			if (member != nullptr && member->id.StartsWith(prefix) && member->id.find(ibT('.'), prefix.length()) == ibString::npos)
				members.push_back(Brief(*member));
		if (!members.empty())
			result.AddField(ibT("members"), ibDataValue::Array(members));

		std::vector<ibDataValue> related;
		for (const ibString& seeAlso : entry->seeAlso)
			related.push_back(ibDataValue::String(seeAlso));
		if (!related.empty())
			result.AddField(ibT("seeAlso"), ibDataValue::Array(related));

		result.AddField(ibT("fromApplication"), ibDataValue::Bool(entry->fromApplication));

		// ⚠ SAID PLAINLY: a draft was written by a machine and has not been
		// through a person. Passing it on as settled documentation is how a wrong
		// answer acquires authority it never earned.
		result.AddField(ibT("reviewed"), ibDataValue::Bool(entry->reviewed));
		return true;
	}
};

MCP_TOOL_REGISTER(ibMcpToolHelpGet);
