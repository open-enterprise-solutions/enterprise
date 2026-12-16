////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : reference - db
////////////////////////////////////////////////////////////////////////////

#include "reference.h"
#include "backend/appData.h"
#include "backend/session/session.h"
#include "backend/metaCollection/partial/commonObject.h"
#include "backend/metaCollection/partial/tabularSection/tabularSection.h"
#include "backend/query/dataQueryBuilder.h"   // L3 door — reference read by key / scan
#include "backend/logger/logger.h"        // a read that FAILED is said out loud, unlike a row that is absent
#include "core/diagnostics/debugTrace.h"     // ibDebugTraceEnabled — the same gate as the hit line
#include "core/stringUtils.h"          // a typed text against a code: the whole of it, case aside
#include "backend/system/value/valueArray.h"   // ibValueArray — ChoiceDataGetProcessing's ChoiceData
#include "backend/system/value/valueMap.h"     // ibValueStructure — …and its Parameters

#include <algorithm>    // the batch's list, sorted and halved
#include <functional>   // std::less over the tables' addresses


bool ibValueReferenceDataObject::ReadData(bool createData)
{
	if (m_metaObject == nullptr || !m_objGuid.isValid())
		return false;

	// ⭐ NO CACHE OF ROWS HERE, deliberately. There used to be one, keyed by (metaobject, guid), and it
	// existed to stop the SAME row being read once per reference object holding that identity. The
	// register removed the twins it was compensating for: there is now one object per identity per
	// session, its own state (Full) says the read already happened, and a row read twice would
	// mean two objects — which can no longer occur. A cache on top of that would only add a second
	// answer to the question the object already answers, and one that goes stale after a write.

	// Load the row by its own key through the L3 door — the FB FIRST / others
	// LIMIT fork and the raw-concat '%s' guid (injection-shaped) are gone. Values
	// come from the L3 selection (GetValue), not the raw result set.
	try {
		ibDataQueryBuilder q;
		q.From(m_metaObject->GetQueryable()).WhereKey(m_objGuid);
		ibReadPageRequest page;
		page.m_count = 1;
		ibDataQueryResult selection = q.Execute(page);
		if (selection.Next()) {
			for (const auto object : m_metaObject->GetGenericAttributeArrayObject())
				if (!m_metaObject->IsDataReference(object->GetAppMetaId()))
					SetObjectValue(object->GetAppMetaId(), selection.GetValue(object->GetQueryColumn()));

			// ⭐ ONE LINE PER ROW ACTUALLY READ — the other half of the register's measurement, paired
			// with the "hit" line and behind the same gate for the same reason: rendering a guid and
			// flushing a line per read costs more than the read on a list of forty.
			static const bool s_traceRefs = ibDebugTraceEnabled("OES_TRACE_REFS");
			if (s_traceRefs)
				ibJournalInfo(ibT("reference"), ibT("read %s <%i>"),
					m_objGuid.GetGuid().str(), static_cast<int>(m_metaObject->GetMetaId()));
			return true;
		}
		return false;   // NO SUCH ROW - a legitimate answer, and the only one this returns quietly
	}
	// THE TWO ANSWERS ARE NOT THE SAME. "There is no such object" is an ordinary result - a reference
	// to something deleted, a key nobody wrote - and it is the `return false` above. "The row could
	// not be read" is a fault: a table that does not exist, a refused connection, a column the query
	// named and the base does not have. Both used to leave through one empty `catch (...)`, so a
	// failure was indistinguishable from an absence, and the caller went on as if the object simply
	// was not there. Five "-204 table unknown" in a row passed through here without a trace while an
	// apply built the very table it was asking about.
	//
	// It stays non-throwing (a presentation asking "who is this reference" must not blow up a form),
	// but the fault is now SAID, with the table it happened on.
	catch (const ibCoreException& err) {
		if (ibLogger* const log = ibApplicationInstance::GetLogger())
			log->Error(ibT("reference"), ibT("read"),
				m_metaObject->GetPhysicalTableName() + ibT(": ") + err.GetErrorDescription());
	}
	catch (...) {
		if (ibLogger* const log = ibApplicationInstance::GetLogger())
			log->Error(ibT("reference"), ibT("read"),
				m_metaObject->GetPhysicalTableName() + ibT(": ") + _("unknown exception"));
	}
	return false;
}

void ibValueReferenceDataObject::ReadBatch()
{
	// THE RAW ONES, asked of the register — every reference this session made since the last batch that nobody
	// has told what it says, held while they are told. Grouped a table at a time; the register holds one object
	// per identity, so a key is one reference here, and the row that comes back for it is that very object.
	const std::vector<ibValuePtr<ibValueReferenceDataObject>> raw = ibReferenceRegistry::Unread();
	if (raw.empty())
		return;
	std::vector<ibValueReferenceDataObject*> byTable(raw.begin(), raw.end());
	std::sort(byTable.begin(), byTable.end(), [](const ibValueReferenceDataObject* a, const ibValueReferenceDataObject* b) {
		return std::less<const ibValueMetaObjectRecordDataRef*>()(a->m_metaObject, b->m_metaObject);
	});

	size_t tableAt = 0;
	while (tableAt < byTable.size()) {
		const ibValueMetaObjectRecordDataRef* const metaObject = byTable[tableAt]->m_metaObject;
		size_t tableEnd = tableAt;
		while (tableEnd < byTable.size() && byTable[tableEnd]->m_metaObject == metaObject)
			++tableEnd;
		const size_t count = tableEnd - tableAt;
		// ⭐ WHAT THE KIND IS SAID BY — its template, once for the table. A kind said without a field (an
		// enumeration) is read whole, each on its own: its values are few, and its order is data a sort needs.
		ibValueMetaObjectRecordDataRef::ibDataDescParameter parameter;
		if (!metaObject->GenerateDataDesc(parameter) || parameter.m_first == nullptr) {
			for (size_t i = tableAt; i < tableEnd; ++i)
				byTable[i]->PrepareRef();
			tableAt = tableEnd;
			continue;
		}
		const std::shared_ptr<const ibBackendQueryColumn> keyColumn = metaObject->GetDataReference()->GetQueryColumn();
		// The KEY travels as the value that names it: the statement spells it straight from the reference's
		// bytes (WhereKeyIn over values), never through text.
		std::vector<ibValue> keys;
		keys.reserve(count);
		for (size_t i = tableAt; i < tableEnd; ++i)
			keys.emplace_back(byTable[i]);
		// Where a table's batch spends its time: the statement, the cursor's rows, the saying of each row.
		ibJournalStopwatch execute, fetch, fill;
		try {
			// ALL THE TABLE'S KEYS IN ONE READ — the provider carries them in as few runs of one statement as
			// its driver takes (ibDbTableProvider::ExecuteRead).
			// …and the row brings what is read of it: the key that says whose row it is, and the template's
			// fields — a read by keys that names its columns projects them and no others.
			ibDataQueryBuilder q;
			q.From(metaObject->GetQueryable()).WhereKeyIn(keys).Select(keyColumn, ibEmptyString)
				.Select(parameter.m_first->GetQueryColumn(), ibEmptyString);
			if (parameter.m_second != nullptr)
				q.Select(parameter.m_second->GetQueryColumn(), ibEmptyString);
			execute.Resume();
			ibDataQueryResult selection = q.Execute(ibReadPageRequest{});   // every row the keys name
			execute.Pause();
			for (;;) {
				fetch.Resume();
				const bool more = selection.Next();
				fetch.Pause();
				if (!more)
					break;
				fill.Resume();
				// WHICH REFERENCE THIS ROW IS — its own key, which comes back as the very object waiting for it:
				// the register hands out the one live instance of an identity, and makes no read to do it.
				const ibValuePtr<ibValueReferenceDataObject> told(selection.GetValue(keyColumn));
				if (told != nullptr && told->m_metaObject == metaObject)
					told->ReadPresentation(parameter.m_first, parameter.m_second, selection);
				fill.Pause();
			}
		}
		// A CANCELLED read is not a failed one: the cancel belongs to whoever started the work, so it goes on
		// up to them rather than being said here as an error, table after table.
		catch (const ibBackendInterruptException&) {
			throw;
		}
		// A read that FAILED — or a key that did not come back, deleted or refused by its rights — leaves
		// its references raw: each reads itself when it is asked, and says there what it found, with the
		// object it happened on.
		catch (const ibCoreException& err) {
			if (ibLogger* const log = ibApplicationInstance::GetLogger())
				log->Error(ibT("reference"), ibT("read"),
					metaObject->GetPhysicalTableName() + ibT(": ") + err.GetErrorDescription());
		}
		catch (...) {
			if (ibLogger* const log = ibApplicationInstance::GetLogger())
				log->Error(ibT("reference"), ibT("read"),
					metaObject->GetPhysicalTableName() + ibT(": ") + _("unknown exception"));
		}
		ibJournalInfo(ibT("reference"), ibT("batch %s: %u keys - execute %lld ms, fetch %lld ms, fill %lld ms"),
			metaObject->GetPhysicalTableName(), static_cast<unsigned>(count), execute.Ms(), fetch.Ms(), fill.Ms());
		tableAt = tableEnd;
	}
}

void ibValueReferenceDataObject::ReadPresentation(const ibValueMetaObjectAttributeBase* first,
	const ibValueMetaObjectAttributeBase* second, const ibDataQueryResult& row)
{
	if (m_state != ibReferenceState::Raw)
		return;   // told already, or read whole: what it says is in hand
	// WHAT IT SAYS: the fields its template names, laid into its own values, each made once, where the row is
	// read. The kind's own rule says them when it is asked (GetString), and a full read later lays the rest
	// beside them.
	SetObjectValue(first->GetAppMetaId(), row.GetValue(first->GetQueryColumn()));
	if (second != nullptr)
		SetObjectValue(second->GetAppMetaId(), row.GetValue(second->GetQueryColumn()));
	m_state = ibReferenceState::Presentation;
}

bool ibValueReferenceDataObject::FindValue(const ibString& input, const ibChoiceCondition& condition, std::vector<ibValue>& out) const
{
	// ⭐ THE MANAGER IS ASKED FIRST — ChoiceDataGetProcessing(ChoiceData, Parameters, StandardProcessing), in
	// its module and in its event handlers. Every quick choice and every choice by typed text comes through
	// here: told StandardProcessing = False, the list is what it put into ChoiceData, and no search is run.
	// Only for whom may read the object's data — the rights come first, as they do for its forms.
	if (m_metaObject->AccessRight_Show()) {
		const ibValuePtr<ibValueArray> choiceData(new ibValueArray());
		const ibValuePtr<ibValueStructure> parameters(new ibValueStructure());
		parameters->Insert(ibT("SearchString"), input);
		// ⭐ AND WHAT THE FIELD NARROWS THE CHOICE BY — its choice parameters, the values of its links
		// already in them (ibChoiceLinkResolver::ResolveParameters): a field of what is chosen and the value
		// it must equal, the same pairs the selection form's list is created with. Always there, empty when
		// nothing narrows, so a handler reads Parameters.Filter without asking first.
		const ibValuePtr<ibValueStructure> filter(new ibValueStructure());
		for (const std::pair<const ibString, ibValue>& parameter : condition.m_parameters)
			filter->Insert(parameter.first, parameter.second);
		parameters->Insert(ibT("Filter"), filter);

		ibValue choiceDataValue(choiceData);
		ibValue parametersValue(parameters);
		ibValue standardProcessing = true;
		ibValue* params[] = { &choiceDataValue, &parametersValue, &standardProcessing };
		ibRuntimeModuleDataObject::ExecAsManagerEvent(m_metaObject, ibT("ChoiceDataGetProcessing"), params, 3);
		if (!standardProcessing.GetBoolean()) {
			out = choiceData->Values();
			return !out.empty();
		}
	}

	// ⭐⭐ THE ROW BEING JUDGED IS THE ROW ALREADY IN HAND.
	//
	// This used to run a QUERY PER ROW: the scan below walked the table, and for every row it built a
	// comparator that went back to the database — `WHERE key = <this row>` — to read the very values
	// the scan had just passed over. A table of N rows cost N + 1 queries to answer one question, and
	// each of them opened a statement, a cursor and a page request of its own.
	//
	// It is now filled FROM the current row of the scan: same values, no second read, and the object
	// lives on the stack for the length of one comparison (the old one was `new` … `wxDELETE`, which
	// also leaked whenever a comparison threw between the two).
	class ibValueDataObjectComparator : public ibValueDataObject {
	public:
		ibValueDataObjectComparator(const ibValueMetaObjectRecordDataRef* metaObject, const ibGuid& guid,
			const ibDataQueryResult& selection)
			: ibValueDataObject(guid, false), m_metaObject(metaObject)
		{
			// Every attribute except the row's own reference — that one IS this object, and reading it
			// back into the value map would only restate the key the object already carries.
			for (const auto object : metaObject->GetGenericAttributeArrayObject())
				if (!metaObject->IsDataReference(object->GetAppMetaId()))
					SetObjectValue(object->GetAppMetaId(), selection.GetValue(object->GetQueryColumn()));
		}

		// Does this row answer to `findData`? The SEARCHED attributes first (a catalog's code and
		// description), then the presentation, which is what a kind with no searchable fields of its
		// own — an enumeration — is recognised by.
		// Case aside, as the database's own match may be: "milk" finds "Milk".
		bool Matches(const ibString& findData) const
		{
			const ibString wanted = findData.Lower();
			for (const auto object : m_metaObject->GetSearchedAttributeObjectArray()) {
				if (GetObjectValue(object->GetAppMetaId()).GetString().Lower().Contains(wanted))
					return true;
			}
			ibString desc;
			return m_metaObject->GenerateDataDesc(this, desc) && desc.Lower().Contains(wanted);
		}

		//get metaData from object
		virtual const ibValueMetaObjectRecordData* GetMetaObject() const {
			return m_metaObject;
		}

	private:
		const ibValueMetaObjectRecordDataRef* m_metaObject;
	};

	// ⭐⭐ THERE IS A CEILING, AND OVER IT THE ANSWER IS "NO LIST".
	//
	// What this feeds is a quick choice — a popup a person picks from at a glance. Past a hundred
	// entries it is not that any more: it does not fit, it cannot be scrolled sensibly, and picking
	// from it is slower than the selection form the caller falls through to when this says no. So the
	// ceiling is a property of the ANSWER, not of the widget drawing it — offering a thousand values
	// as a "quick" choice is the wrong answer even on a screen that could show them.
	//
	// It also bounds the READ. This used to scan the whole table with no limit, so asking a catalog of
	// a million rows for a quick choice read a million rows to build a list nobody could use.
	// One row PAST the ceiling is fetched deliberately: that is what tells "exactly a hundred" (a
	// legitimate list) from "at least a hundred and one" (no list at all).
	static const size_t kQuickListCeiling = 100;
	try {
		// ⭐ AN EMPTY REQUEST IS "EVERYTHING", and it is the commonest one — it is what a quick choice
		// asks. `Contains(wxEmptyString)` is true of every string, so the old code proved that per row
		// by materialising every attribute of it first. Nothing about the row can change the answer,
		// so nothing about the row is read.
		const bool everything = input.IsEmpty();

		// ⭐ WHAT THE KIND IS SAID BY — its template, asked once for both roads below. A kind said by no field lists the
		// values it says (GenerateDataDesc — an enumeration its members, as written), and a value of it is found AMONG
		// THOSE: they are declared, and its table only mirrors them — in the studio, as of the application last applied,
		// so a member just added was found by no name (the #773 run, 2026-12-15).
		ibValueMetaObjectRecordDataRef::ibDataDescParameter presented;
		const bool saidByFields = m_metaObject->GenerateDataDesc(presented) && presented.m_first != nullptr;
		if (!saidByFields && !presented.m_declared.empty()) {
			// The name the author wrote first — the member a query's value(...) names (ResolveQueryConstant) — then what
			// each says, as a row is ranked below: the whole of it, its start, a part; within one rank, the order written.
			// Under each `field = value` pair the choice is made under, as a row is, asked of the member itself.
			ibValue named;
			const bool byName = !everything && m_metaObject->ResolveQueryConstant(input, named);
			const ibString wanted = input.Lower();
			// 🛑 ITS OWN WORD, NOT ITS TYPE'S: in the studio a member says itself whole (`EnumerationRef.Kinds.Goods`,
			// ibValueReferenceDataObject::GetString), so a part of the TYPE's name found every member — `Kind` was taken
			// as Goods (the #773 run, 2026-12-15). The type before it is left out, as MCP reads a member (ReadDeclared).
			const ibString prefix = ibValue(ibValueReferenceDataObject::Create(m_metaObject)).GetClassName() + ibT(".");
			std::vector<std::pair<int, ibValue>> ranked;
			for (const ibGuid& guid : presented.m_declared) {
				ibValueReferenceDataObject* const reference = ibValueReferenceDataObject::Create(m_metaObject, guid);
				const ibValue member(reference);

				bool under = true;
				for (const std::pair<const ibString, ibValue>& pair : condition.m_parameters) {
					const std::shared_ptr<const ibBackendQueryColumn> column =
						m_metaObject->GetQueryable()->ResolveColumnByName(pair.first);
					ibValue held;
					if (column != nullptr && !(reference->GetValueByMetaId(column->GetColumnId(), held)
						&& held.CompareValueEQ(pair.second)))
						under = false;
				}
				if (!under)
					continue;

				ibString said = member.GetString();
				ibString own;
				if (said.StartsWith(prefix, &own))
					said = own;
				said = said.Lower();
				const int rank = everything ? 0
					: byName && member.CompareValueEQ(named) ? 0
					: said == wanted ? 1
					: said.StartsWith(wanted) ? 2
					: said.Contains(wanted) ? 3
					: -1;
				if (rank >= 0)
					ranked.emplace_back(rank, member);
			}
			if (ranked.size() > kQuickListCeiling)
				return false;   // over the ceiling, as the rows below are: no list rather than a cut one
			std::stable_sort(ranked.begin(), ranked.end(),
				[](const auto& a, const auto& b) { return a.first < b.first; });
			for (const auto& entry : ranked)
				out.push_back(entry.second);
			return !out.empty();
		}

		ibDataQueryBuilder q;
		q.From(m_metaObject->GetQueryable());

		// ⭐ AMONG WHAT THE CHOICE IS MADE UNDER — each `field = value` pair, as the choice form's list is born with it
		// (ibNewList, valueDynamicList.cpp): what is typed finds no more than the form would show (Max, 2026-11-09, a
		// typed warehouse taken that its narrowed list did not hold). A pair naming a field this kind has not is another
		// type's of a composite field, and narrows nothing here.
		for (const std::pair<const ibString, ibValue>& parameter : condition.m_parameters) {
			if (std::shared_ptr<const ibBackendQueryColumn> column = m_metaObject->GetQueryable()->ResolveColumnByName(parameter.first))
				q.Where(std::move(column), parameter.second);
		}

		// ⭐⭐ THE TEXT IS LOOKED FOR IN THE DATABASE, NOT AMONG THE FIRST HUNDRED ROWS. The read below
		// took the table's first 101 rows with no condition and matched the text among them, so in a
		// chart of accounts or a catalog of any size the item typed for was found only if it happened
		// to be near the front - "63" found nothing, while the account was there (Max, 2026-09-16:
		// "the search looks by name - it should be by code or by name"). Where every attribute the kind
		// is searched by holds text (a catalog's and a chart's Code and Description), each is asked to
		// CONTAIN it, joined by OR, and the ceiling below then counts matches, not rows. A kind searched
		// by something else too (a document by its date) is narrowed by the text's words instead (below).
		// ⭐ A NUMBER CODE IS ASKED TO BEGIN WITH THE DIGITS TYPED (#646, after open-enterprise-solutions/enterprise#626): a
		// code whose type is a number left the kind out of this road, and the scan found an item only among the first hundred
		// rows. `12` is 12, 120..129, 1200..1299 … up to the code's length, one range per digit it may still have - no cast
		// to text, so every engine and the code's index answer it. Where the text is not digits the number code is left out,
		// and the description still answers.
		std::vector<ibValueMetaObjectAttributeBase*> searched = m_metaObject->GetSearchedAttributeObjectArray();
		const bool textOnly = !searched.empty() && std::all_of(searched.begin(), searched.end(),
			[](const ibValueMetaObjectAttributeBase* attribute) {
				return attribute != nullptr && (attribute->ContainType(ibValueTypes::TYPE_STRING)
					|| attribute->ContainType(ibValueTypes::TYPE_NUMBER));
			});
		if (!everything && textOnly) {
			const bool digits = std::all_of(input.begin(), input.end(),
				[](ibChar c) { return c >= ibT('0') && c <= ibT('9'); });
			const auto beginsWith = [&input](const ibValueMetaObjectAttributeBase* attribute) -> ibQueryPredicatePtr {
				size_t first = 0;
				while (first + 1 < input.length() && input[first] == ibT('0'))
					++first;   // a number keeps no leading zeros, so neither does what it begins with
				const ibString typed = input.Mid(first);
				const size_t length = attribute->GetTypeDesc().GetPrecision();
				if (typed.length() > length)
					return nullptr;   // more digits than the code has: it begins with none of them
				ibNumber low(typed);
				ibNumber high = low;
				ibQueryPredicatePtr ranges;
				for (size_t more = 0; typed.length() + more <= length; ++more) {
					const ibQueryPredicatePtr range = ibQueryPredicate::Compose(ibQueryPredicateKind::And,
						ibQueryPredicate::Leaf(ibQueryCondition{ attribute->GetQueryColumn(), ibQueryFilterOp::GreaterEqual, ibValue(low) }),
						ibQueryPredicate::Leaf(ibQueryCondition{ attribute->GetQueryColumn(), ibQueryFilterOp::LessEqual, ibValue(high) }));
					ranges = ranges ? ibQueryPredicate::Compose(ibQueryPredicateKind::Or, ranges, range) : range;
					if (low.IsZero())
						break;   // `0` begins nothing longer than itself
					low = low * ibNumber(10);
					high = high * ibNumber(10) + ibNumber(9);
				}
				return ranges;
			};
			ibQueryPredicatePtr any;
			for (const ibValueMetaObjectAttributeBase* attribute : searched) {
				ibQueryPredicatePtr leaf;
				if (attribute->ContainType(ibValueTypes::TYPE_STRING))
					leaf = ibQueryPredicate::Leaf(
						ibQueryCondition{ attribute->GetQueryColumn(), ibQueryFilterOp::Like, ibValue(ibT("%") + input + ibT("%")) });
				else if (digits)
					leaf = beginsWith(attribute);
				if (!leaf)
					continue;
				any = any ? ibQueryPredicate::Compose(ibQueryPredicateKind::Or, any, leaf) : leaf;
			}
			if (any)
				q.Where(any);
		}
		// ⭐ A KIND SEARCHED BY A DATE TOO (a document: its number, its date) IS NARROWED BY THE WORDS OF THE TEXT — a field
		// of it holding text that holds one of them, AND its date in the day one of them names — and the rows read are then
		// judged by their presentation whole (Matches below): a document's presentation as its cell reads and Copy gives it
		// ("Receipt 00000000006 of 01.01.2025 08:00:00") finds that document wherever it is in the table; the first hundred
		// rows read with no condition held it only by chance (2026-11-15). A word of the kind's own name is said by every
		// row and narrows nothing; none left, the scan stays as it was.
		else if (!everything) {
			const ibString synonym = m_metaObject->GetSynonym().Lower();
			ibQueryPredicatePtr texts, dates;
			for (size_t from = 0; from < input.length();) {
				size_t to = input.find(ibT(' '), from);
				if (to == ibString::npos)
					to = input.length();
				const ibString word = input.Mid(from, to - from);
				from = to + 1;
				if (word.IsEmpty() || synonym.Contains(word.Lower()))
					continue;
				ibDateTime day;
				const bool isDay = day.FromString(word) && day == day.GetDayStart() && day.Format(ibT("%d.%m.%Y")) == word;
				for (const ibValueMetaObjectAttributeBase* attribute : searched) {
					if (attribute == nullptr)
						continue;
					if (isDay && attribute->ContainType(ibValueTypes::TYPE_DATE)) {
						const ibQueryPredicatePtr within = ibQueryPredicate::Compose(ibQueryPredicateKind::And,
							ibQueryPredicate::Leaf(ibQueryCondition{ attribute->GetQueryColumn(), ibQueryFilterOp::GreaterEqual, ibValue(day) }),
							ibQueryPredicate::Leaf(ibQueryCondition{ attribute->GetQueryColumn(), ibQueryFilterOp::Less, ibValue(day.AddDays(1)) }));
						dates = dates ? ibQueryPredicate::Compose(ibQueryPredicateKind::Or, dates, within) : within;
					}
					else if (!isDay && attribute->ContainType(ibValueTypes::TYPE_STRING)) {
						const ibQueryPredicatePtr holds = ibQueryPredicate::Leaf(
							ibQueryCondition{ attribute->GetQueryColumn(), ibQueryFilterOp::Like, ibValue(ibT("%") + word + ibT("%")) });
						texts = texts ? ibQueryPredicate::Compose(ibQueryPredicateKind::Or, texts, holds) : holds;
					}
				}
			}
			if (texts && dates)
				q.Where(ibQueryPredicate::Compose(ibQueryPredicateKind::And, texts, dates));
			else if (texts || dates)
				q.Where(texts ? texts : dates);
		}

		ibReadPageRequest page;
		page.m_count = static_cast<int>(kQuickListCeiling) + 1;
		ibDataQueryResult selection = q.Execute(page);
		// ⭐⭐ THE IDENTITY IS ASKED FOR BY NAME, NOT PICKED OFF THE END OF A SORT.
		//
		// This used to take the LAST item of the identity sort and call it the identity column — true
		// only for as long as that sort ended with the key. It stopped being true the moment an object
		// gained an ordering of its own (an enumeration sorts by Order first, by reference second), and
		// the "identity" read was then whatever column happened to sit last. A number, and the guid was
		// duly parsed out of its text.
		//
		// The reference IS the identity of a reference object and the metaobject says so directly, so
		// there is nothing to infer and nothing that a change of sort can move out from under this.
		const std::shared_ptr<const ibBackendQueryColumn> keyCol = m_metaObject->GetDataReference()->GetQueryColumn();

		// ⭐ HOW WELL A ROW ANSWERS, so the best comes first - the caller that types takes the FIRST
		// (ibFieldViewInput::TextProcessing). By the searched attributes in their order (a code before a
		// description): the whole of it, then its beginning, then anywhere in it. "63" is account 63,
		// before 631 and before a name that happens to hold the digits.
		std::vector<std::pair<std::pair<int, ibString>, ibValue>> ranked;   // (rank, what it reads as) -> the value
		const auto rankOf = [&](const ibDataQueryResult& row) {
			int attributeAt = 0;
			for (const ibValueMetaObjectAttributeBase* attribute : searched) {
				if (attribute != nullptr) {
					const ibString text = row.GetValue(attribute->GetQueryColumn()).GetString();
					if (stringUtils::IsSameAs(text, input))
						return attributeAt * 3;
					if (text.Lower().StartsWith(input.Lower()))
						return attributeAt * 3 + 1;
					if (text.Lower().Contains(input.Lower()))
						return attributeAt * 3 + 2;
				}
				++attributeAt;
			}
			return attributeAt * 3;   // matched by its presentation only
		};

		// ⭐⭐ THE IDENTITY COLUMN ALREADY *IS* THE REFERENCE — there is nothing to convert.
		//
		// It used to read that column, boil it down to a guid and build a NEW reference from it, which
		// was two objects for one row and one identity making a round trip through a form it does not
		// hold. It also broke the moment the identity column stopped being a raw guid field and became
		// the object's own reference: the guid was then extracted from the value's TEXT, which for a
		// reference is its PRESENTATION — a description, or "Not found <…>" — and identity by
		// appearance is not identity.
		//
		// The row hands out the very value the caller wants. Ask it what it is, and pass it on.
		//
		// …and WHAT IT SAYS is in the row as well, every column of the kind having been read: each row's reference
		// is told it here (ReadPresentation), so asking what a found one says — the order below, the list it lands
		// in — is not a second read of the same rows (ReadBatch). The template is the one asked above.
		while (selection.Next()) {
			const ibValue rowValue = selection.GetValue(keyCol);
			ibValueReferenceDataObject* const rowReference = rowValue.ConvertToType<ibValueReferenceDataObject>();
			// A reference object's identity column ALWAYS holds a reference — anything else means this
			// read is looking at the wrong column, which is a defect here and not a property of the row.
			// Skipping rows quietly would hide it and hand back a short list that looks complete.
			if (rowReference == nullptr) {
				ibASSERT_MSG(false, ibT("FindValue: the identity column did not answer with a reference"));
				return false;
			}
			if (saidByFields)
				rowReference->ReadPresentation(presented.m_first, presented.m_second, selection);
			if (everything || ibValueDataObjectComparator(m_metaObject, rowReference->GetGuid().GetGuid(), selection).Matches(input))
				ranked.emplace_back(std::make_pair(everything ? 0 : rankOf(selection), ibString()), rowValue);
		}
		// Over the ceiling — hand back NOTHING rather than a truncated list. A list cut off at a
		// hundred looks complete and is not, so the value a person wants may simply be absent from it
		// with nothing said; refusing sends them to the selection form, where everything is reachable.
		if (ranked.size() > kQuickListCeiling)
			return false;

		// The best answer first, and within one rank by what each reads as — said ONCE a row, here, from what it
		// was told above: the sort compares n·log n times, a reference builds its presentation anew each time it
		// is asked (a checked build asks twice, verifying the order), and that was most of this search's time
		// (measured 2026-11-30).
		for (auto& entry : ranked)
			entry.first.second = entry.second.GetString();
		std::stable_sort(ranked.begin(), ranked.end(),
			[](const auto& a, const auto& b) { return a.first < b.first; });
		for (const auto& entry : ranked)
			out.push_back(entry.second);
		return out.size() > 0;
	}
	catch (...) { return false; }
}