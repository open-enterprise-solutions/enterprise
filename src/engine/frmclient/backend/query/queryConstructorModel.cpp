#include "queryConstructorModel.h"

#include "frmclient/backend/metaCollection/partial/reference/reference.h"   // ibValueReferenceDataObject — the fields' [+]
#include "frmclient/mainFrame/mainFrame.h"
#include "frmclient/win/dlgs/settings/settingsFieldTree.h"   // ibReadSettingsFields — a field as the server writes it
#include "protocol/protocol.h"
#include "protocol/protocolStudio.h"   // ibProtocol::ibView::ibQueryConstructor
#include "core/query/queryParser.h"   // ibQueryParser - what the engine said is missing, read as an expression
#include "core/query/queryRender.h"   // ibRenderQueryPackage — the package, as the server is asked about it
#include "core/core_exception.h"           // ibCoreException — the engine's verdict, in its words
#include "core/guid.h"                // an application picture's name
#include "core/serialize/dataBuilder.h"   // a type, as the server wrote it
#include "frmclient/backend/serialize/dataProtocol.h"   // ibReadProtocolNode — …read off the answer
#include "frmclient/backend/compiler/value.h"           // ibValue::ReadClasses — the classes the answer names

#include <map>

namespace {

// WHAT A TAB'S VIEW ALREADY SAID OF A TEXT — its query's fields, kept by the tab's id: the panel reads them as it is
// built and again as each tree is filled, and the same text asks the server once.
struct ibKnownQueryFields {
	ibString       m_text;
	ibProtocolNode m_answer;
};

// …and a dynamic list's, by its main table and text.
struct ibKnownListFields {
	ibAppMetaId m_mainTable;
	ibString       m_text;
	ibProtocolNode m_answer;
};

std::map<long long, ibKnownListFields>& KnownListFields()
{
	static std::map<long long, ibKnownListFields> s_known;
	return s_known;
}

std::map<long long, ibKnownQueryFields>& KnownQueryFields()
{
	static std::map<long long, ibKnownQueryFields> s_known;
	return s_known;
}

// The question's fields, as a settings window's field tree reads them: the name, how the source calls it, the type,
// whether the options leave it. The constructor's tree shows the name.
std::vector<ibQueryConstructorField> ReadQueryFields(const ibProtocolNode& described)
{
	std::vector<ibQueryConstructorField> fields;
	for (ibSettingsPlainField& plain : ibReadSettingsFields(described)) {
		ibQueryConstructorField field;
		field.m_name = plain.m_name;
		field.m_presentation = plain.m_name;
		field.m_caption = plain.m_presentation;
		field.m_type = std::move(plain.m_type);
		field.m_available = plain.m_available;
		fields.push_back(std::move(field));
	}
	return fields;
}

} // namespace

void ibQueryFieldsKnown(long long tabId, const ibString& text, const ibProtocolNode& answer)
{
	KnownQueryFields()[tabId] = ibKnownQueryFields{ text, answer };
}

void ibQueryFieldsForget(long long tabId)
{
	KnownQueryFields().erase(tabId);
	KnownListFields().erase(tabId);
}

namespace {

// THE TAB'S ANSWER FOR A DYNAMIC LIST (Kind Source {Id, Text}) — asked once per main table and text, kept by the tab.
bool FetchListSource(ibAppMetaId mainTable, const ibString& text, const ibMetaData* metaData, ibProtocolNode& answer)
{
	if (metaData == nullptr || metaData->GetTabId() == 0)
		return false;
	if (!mainTable.IsOk() && ibString(text).Trim(true).Trim(false).IsEmpty())
		return false;

	const long long tabId = metaData->GetTabId();
	const auto known = KnownListFields().find(tabId);
	if (known != KnownListFields().end() && known->second.m_mainTable == mainTable && known->second.m_text == text) {
		answer = known->second.m_answer;
		return true;
	}
	ibProtocolNode request;
	request.SetValue(ibProtocol::ibView::ibComposer::Kind, static_cast<long long>(ibProtocol::ibView::ibComposer::ibRequest::Source))
		.SetValue(ibProtocol::ibView::ibComposer::Text, text);
	if (mainTable.IsOk())
		request.SetValue(ibProtocol::ibView::ibComposer::Id, mainTable);
	if (!metaData->Fetch(request, answer))
		return false;
	KnownListFields()[tabId] = ibKnownListFields{ mainTable, text, answer };
	return true;
}

} // namespace

std::vector<ibSettingsPlainField> ibListSourceFields(ibAppMetaId mainTable, const ibString& text, const ibMetaData* metaData,
	ibString* error)
{
	if (error != nullptr)
		error->clear();

	ibProtocolNode answer;
	if (!FetchListSource(mainTable, text, metaData, answer))
		return {};
	ibValueReferenceDataObject::ReadReferences(answer.FindChild(ibProtocol::ibView::ibComposer::References));
	if (error != nullptr)
		*error = answer.GetString(ibProtocol::ibView::ibComposer::Error);
	return ibReadSettingsFields(answer.FindChild(ibProtocol::ibView::ibComposer::Fields));
}

ibString ibQueryTextOfSource(ibAppMetaId mainTable, const ibMetaData* metaData)
{
	// …the same answer, for the main table alone: the server writes its query with the fields (Text).
	ibProtocolNode answer;
	if (!mainTable.IsOk() || !FetchListSource(mainTable, ibString(), metaData, answer))
		return ibString();
	return answer.GetString(ibProtocol::ibView::ibComposer::Text);
}

namespace {

// WHAT THE SERVER SAYS OF A QUERY TEXT — its Fields, References, ParameterTypes, Error; false where nobody was there to say it.
bool FetchQueryFields(const ibString& text, const ibMetaData* metaData, ibProtocolNode& answer)
{
	ibFrontendMainFrame* const frame = ibFrontendMainFrame::GetFrame();
	if (frame == nullptr)
		return false;

	// ⭐ A TAB'S APPLICATION ASKS ITS TAB — a composer's panel: the text is the one being edited there, so its fields
	// are the tab's answer for it (fetch {Tab, Request: {Kind: Fields, Text}}); the text the tab's view was drawn with
	// was said with the view, and asks nothing.
	if (metaData != nullptr && metaData->GetTabId() != 0) {
		// An empty text has no fields — a new composition's window opens without asking.
		if (ibString(text).Trim(true).Trim(false).IsEmpty())
			return false;
		const long long tabId = metaData->GetTabId();
		const auto known = KnownQueryFields().find(tabId);
		if (known != KnownQueryFields().end() && known->second.m_text == text) {
			answer = known->second.m_answer;
		}
		else {
			ibProtocolNode request;
			request.SetValue(ibProtocol::ibView::ibComposer::Kind, static_cast<long long>(ibProtocol::ibView::ibComposer::ibRequest::Fields))
				.SetValue(ibProtocol::ibView::ibComposer::Text, text);
			if (!metaData->Fetch(request, answer))
				return false;
			ibQueryFieldsKnown(tabId, text, answer);
		}
		return true;
	}

	// …A WINDOW THE SERVER ASKED reads the question's: what it described with it.
	answer = frame->GetRequest();
	return true;
}

} // namespace

std::vector<ibQueryConstructorField> ibQueryFieldsOfText(const ibString& text, const ibMetaData* metaData, ibString* error)
{
	if (error != nullptr)
		error->clear();

	ibProtocolNode answer;
	if (!FetchQueryFields(text, metaData, answer))
		return {};
	if (metaData != nullptr && metaData->GetTabId() != 0) {
		ibValueReferenceDataObject::ReadReferences(answer.FindChild(ibProtocol::ibView::ibComposer::References));
		ibValue::ReadClasses(answer.FindChild(ibProtocol::ibView::ibComposer::Classes));
		if (error != nullptr)
			*error = answer.GetString(ibProtocol::ibView::ibComposer::Error);
	}
	return ReadQueryFields(answer.FindChild(ibProtocol::ibView::ibComposer::Fields));
}

std::map<ibString, ibTypeDescription> ibQueryParameterTypesOfText(const ibString& text, const ibMetaData* metaData)
{
	std::map<ibString, ibTypeDescription> types;
	ibProtocolNode answer;
	if (!FetchQueryFields(text, metaData, answer))
		return types;
	for (const ibProtocolNode& row : answer.FindChild(ibProtocol::ibView::ibComposer::ParameterTypes).Children()) {
		auto type = std::make_shared<ibDataNode>();
		ibReadProtocolNode(row.FindChild(ibProtocol::ibView::ibComposer::Type), *type);
		ibTypeDescriptionMemory::ReadNode(ibDataValue::Child(type), types[row.GetString(ibProtocol::ibView::ibComposer::Name)]);
	}
	return types;
}

//////////////////////////////////////////////////////////////////////
// ibQueryConstructorModel — the desktop's model, under its name
//////////////////////////////////////////////////////////////////////

namespace qc = ibProtocol::ibView::ibQueryConstructor;

// WHAT THE TAB ALREADY ANSWERED, for the model's life: the sources once, each source's fields and parameters once, a
// reference's fields once per target. The window asks at every edit; the server is asked once per question.
struct ibQueryModelAnswers {
	bool                                   m_sourcesAsked = false;
	ibProtocolNode                         m_sources;
	std::map<ibString, ibProtocolNode>     m_fields;       // by the source as written (and its slot)
	std::map<ibString, ibProtocolNode>     m_parameters;   // by the source as written
	std::map<ibAppMetaId, ibProtocolNode>     m_expanded;     // by a reference's target
};

namespace {

// A FIELD'S PICTURE AS THE SERVER NAMED IT (ibBackendPicture::SendPicture): an engine picture by its number, a
// application's by its guid. A picture sent as its PNG has no name to keep — the drawer's default.
ibPictureDescription PictureOf(const ibDataValue& picture)
{
	const ibString sent = picture.Kind() == ibDataKind::String ? ibString(picture.AsString()) : ibString();
	unsigned long long id = 0;
	if (!sent.IsEmpty() && sent.ToULongLong(&id))
		return ibPictureDescription(static_cast<ibPictureId>(id));
	const ibGuid guid(sent);
	if (!sent.IsEmpty() && guid.isValid())
		return ibPictureDescription(guid);
	return ibPictureDescription();
}

// ONE FIELD AS THE DESKTOP'S FieldOfColumn MAKES IT — from a row the server wrote as a settings field tree reads it;
// what its type refers to, asked of the references the server described with the same answer.
ibQueryConstructorField FieldOfRow(const ibQueryConstructorModel& model, ibSettingsPlainField&& row)
{
	ibQueryConstructorField field;
	field.m_name           = row.m_name;
	field.m_presentation   = row.m_name;   // the constructor speaks the query's language — the name
	field.m_caption        = row.m_presentation;
	field.m_type           = std::move(row.m_type);
	model.ResolveReference(field);
	field.m_picture        = PictureOf(row.m_picture);
	field.m_available      = row.m_available;
	return field;
}

std::vector<ibQueryConstructorField> FieldsOfRows(const ibQueryConstructorModel& model, const ibProtocolNode& answer,
	const char* rows, const char* references)
{
	ibValueReferenceDataObject::ReadReferences(answer.FindChild(references));
	std::vector<ibQueryConstructorField> fields;
	for (ibSettingsPlainField& row : ibReadSettingsFields(answer.FindChild(rows)))
		fields.push_back(FieldOfRow(model, std::move(row)));
	return fields;
}

// THE SOURCE AS A FROM WRITES IT, its arguments too — what decides its columns (a turnover's periodicity), and the key
// its answer is kept by. No alias: the fields are the table's.
ibString SourceText(const ibQuerySource& source)
{
	ibString text;
	for (size_t i = 0; i < source.m_name.size(); ++i)
		text += (i > 0 ? ibT(".") : ibT("")) + source.m_name[i];
	if (!source.m_args.empty()) {
		text += ibT("(");
		for (size_t i = 0; i < source.m_args.size(); ++i) {
			if (i > 0)
				text += ibT(", ");
			if (source.m_args[i])
				text += ibRenderQueryExpr(*source.m_args[i]);
		}
		text += ibT(")");
	}
	return text;
}

} // namespace

ibQueryConstructorModel::ibQueryConstructorModel(const ibMetaData* metaData)
	: m_metaData(metaData), m_known(std::make_shared<ibQueryModelAnswers>())
{
}

// THE WALK IS THE SERVER'S — the desktop walks its factory's descriptors; the tab answers with that walk, sorted
// (request Sources).
std::vector<ibQueryConstructorSource> ibQueryConstructorModel::GetSources() const
{
	if (!m_known->m_sourcesAsked) {
		m_known->m_sourcesAsked = true;
		ibProtocolNode request;
		request.SetValue(qc::Kind, static_cast<long long>(qc::ibRequest::Sources));
		if (m_metaData == nullptr || !m_metaData->Fetch(request, m_known->m_sources))
			m_known->m_sources = ibProtocolNode();
	}
	std::vector<ibQueryConstructorSource> out;
	for (const ibProtocolNode& row : m_known->m_sources.FindChild(qc::Sources).Children()) {
		ibQueryConstructorSource source;
		for (const ibProtocolNode& segment : row.GetList(qc::Path))
			source.m_path.push_back(segment.AsString());
		source.m_presentation = row.GetString(qc::Presentation);
		source.m_platform = row.GetBool(qc::Platform);
		source.m_lockable = row.GetBool(qc::Lockable);
		if (!source.m_path.empty())
			out.push_back(std::move(source));
	}
	return out;
}

// THE KIND'S ROW of the same answer (request Sources) — its picture is the kind's, and every table of it wears it.
ibString ibQueryConstructorModel::KindPicture(const ibString& kind) const
{
	GetSources();   // asked once, for the model's life
	for (const ibProtocolNode& row : m_known->m_sources.FindChild(qc::Kinds).Children())
		if (row.GetString(qc::Name).IsSameAs(kind, false))
			return row.GetString(qc::Picture);
	return ibString();
}

// THE DESKTOP'S ibQueryLowering::CheckNames, asked of the tab with the whole text (request Check) each time the window
// asks it. Off a tab, nobody to ask: silence — the desktop's answer for what it cannot verify.
void ibQueryConstructorModel::CheckNames(const ibQueryPackage& package) const
{
	ibProtocolNode request, answer;
	request.SetValue(qc::Kind, static_cast<long long>(qc::ibRequest::Check))
		.SetValue(qc::Text, ibRenderQueryPackage(package));
	if (m_metaData == nullptr || !m_metaData->Fetch(request, answer))
		return;
	const ibString error = answer.GetString(qc::Error);
	if (!error.IsEmpty())
		ibCoreException::Error(ibT("%s"), error);
}

// …AND ITS UngroupedProjections, of the select the window is on — the same request, with the select named.
std::vector<ibQueryAstExprPtr> ibQueryConstructorModel::UngroupedProjections(const ibQueryPackage& package,
	size_t statement, int unionBranch) const
{
	ibProtocolNode request, answer;
	request.SetValue(qc::Kind, static_cast<long long>(qc::ibRequest::Check))
		.SetValue(qc::Text, ibRenderQueryPackage(package))
		.SetValue(qc::Statement, static_cast<long long>(statement))
		.SetValue(qc::UnionBranch, static_cast<long long>(unionBranch));
	std::vector<ibQueryAstExprPtr> out;
	if (m_metaData == nullptr || !m_metaData->Fetch(request, answer))
		return out;
	ibQueryParser parser;
	for (const ibProtocolNode& missing : answer.GetList(qc::UngroupedProjections))
		out.push_back(parser.ParseExpression(missing.AsString()));   // a field, or a computed one whole: as the engine wrote it
	return out;
}

// THE DESCRIPTOR'S ANSWER, asked of the tab (request SourceParameters) — a source with fewer than two segments, or a
// nested one, has no descriptor on the desktop either.
std::vector<ibQuerySourceParameter> ibQueryConstructorModel::GetSourceParameters(const ibQuerySource& source) const
{
	std::vector<ibQuerySourceParameter> out;
	if (source.m_name.size() < 2 || source.m_subquery)
		return out;
	const ibString text = SourceText(source);
	auto known = m_known->m_parameters.find(text);
	if (known == m_known->m_parameters.end()) {
		ibProtocolNode request, answer;
		request.SetValue(qc::Kind, static_cast<long long>(qc::ibRequest::SourceParameters)).SetValue(qc::Source, text);
		if (m_metaData == nullptr || !m_metaData->Fetch(request, answer))
			answer = ibProtocolNode();
		known = m_known->m_parameters.emplace(text, answer).first;
	}
	for (const ibProtocolNode& row : known->second.FindChild(qc::Parameters).Children()) {
		ibQuerySourceParameter parameter;
		parameter.m_name = row.GetString(qc::Name);
		parameter.m_condition = row.GetBool(qc::Condition);
		auto type = std::make_shared<ibDataNode>();
		ibReadProtocolNode(row.FindChild(qc::Type), *type);
		ibTypeDescriptionMemory::ReadNode(ibDataValue::Child(type), parameter.m_type);
		parameter.m_required = row.GetBool(qc::Required);
		for (const ibProtocolNode& choice : row.GetList(qc::Choices))
			parameter.m_choices.push_back(choice.AsString());
		parameter.m_description = row.GetString(qc::Description);
		parameter.m_consumedBySource = row.GetBool(qc::ConsumedBySource);
		parameter.m_default = row.GetString(qc::Default);
		out.push_back(std::move(parameter));
	}
	return out;
}

// THE CONDITION'S OWN SET (the descriptor's GetConditionColumns) — request Fields with the slot.
std::vector<ibQueryConstructorField> ibQueryConstructorModel::GetConditionFields(const ibQuerySource& source,
	const ibString& slot) const
{
	if (source.m_name.size() < 2 || source.m_subquery)
		return {};
	const ibString text = SourceText(source);
	const ibString key = text + ibT("\n") + slot + ibT("\nslot");
	auto known = m_known->m_fields.find(key);
	if (known == m_known->m_fields.end()) {
		ibProtocolNode request, answer;
		request.SetValue(qc::Kind, static_cast<long long>(qc::ibRequest::Fields)).SetValue(qc::Source, text)
			.SetValue(qc::Slot, slot);
		if (m_metaData == nullptr || !m_metaData->Fetch(request, answer))
			answer = ibProtocolNode();
		known = m_known->m_fields.emplace(key, answer).first;
	}
	return FieldsOfRows(*this, known->second, qc::Fields, qc::References);
}

// …A TABLE'S OWN REFERENCE TYPE, from the catalogue's answer (request Sources) — its row's Reference.
ibClassId ibQueryConstructorModel::ReferenceOfTable(const std::vector<ibString>& path) const
{
	GetSources();   // the answer it is read from
	for (const ibProtocolNode& row : m_known->m_sources.FindChild(qc::Sources).Children()) {
		const std::vector<ibProtocolNode> segments = row.GetList(qc::Path);
		if (segments.size() != path.size())
			continue;
		bool same = true;
		for (size_t i = 0; i < path.size() && same; ++i)
			same = segments[i].AsString().IsSameAs(path[i], false);
		unsigned long long clsid = 0;
		if (same && row.GetString(qc::Reference).ToULongLong(&clsid))
			return static_cast<ibClassId>(clsid);
	}
	return 0;
}

// …and the table a reference type names: the row whose Reference it is, its path joined.
ibString ibQueryConstructorModel::TableOfReference(ibClassId reference) const
{
	GetSources();   // the answer it is read from
	for (const ibProtocolNode& row : m_known->m_sources.FindChild(qc::Sources).Children()) {
		unsigned long long clsid = 0;
		if (!row.GetString(qc::Reference).ToULongLong(&clsid) || static_cast<ibClassId>(clsid) != reference)
			continue;
		ibString name;
		for (const ibProtocolNode& segment : row.GetList(qc::Path))
			name += (name.IsEmpty() ? ibT("") : ibT(".")) + segment.AsString();
		return name;
	}
	return ibString();
}

// A REAL SOURCE answers through its descriptor, the server's — asked with its arguments, which decide its columns.
std::vector<ibQueryConstructorField> ibQueryConstructorModel::GetTableFields(const ibQuerySource& source) const
{
	const ibString text = SourceText(source);
	auto known = m_known->m_fields.find(text);
	if (known == m_known->m_fields.end()) {
		ibProtocolNode request, answer;
		request.SetValue(qc::Kind, static_cast<long long>(qc::ibRequest::Fields)).SetValue(qc::Source, text);
		if (m_metaData == nullptr || !m_metaData->Fetch(request, answer))
			answer = ibProtocolNode();
		known = m_known->m_fields.emplace(text, answer).first;
	}
	return FieldsOfRows(*this, known->second, qc::Fields, qc::References);
}

// ONE LEVEL DOWN A REFERENCE — the composer's Expand, asked of the same tab with the table (what the desktop's factory
// resolves by its id).
std::vector<ibQueryConstructorField> ibQueryConstructorModel::GetTableFields(const ibAppMetaId& table) const
{
	auto known = m_known->m_expanded.find(table);
	if (known == m_known->m_expanded.end()) {
		ibProtocolNode request, answer;
		request.SetValue(ibProtocol::ibView::ibComposer::Kind,
			static_cast<long long>(ibProtocol::ibView::ibComposer::ibRequest::Expand));
		request.AddItem(ibProtocol::ibView::ibComposer::Targets, table.GetValue());
		if (m_metaData == nullptr || !m_metaData->Fetch(request, answer))
			answer = ibProtocolNode();
		known = m_known->m_expanded.emplace(table, answer).first;
	}
	return FieldsOfRows(*this, known->second, ibProtocol::ibView::ibComposer::Expanded,
		ibProtocol::ibView::ibComposer::References);
}

std::vector<ibAppMetaId> ibQueryConstructorModel::ConvertToMetaIds(const std::vector<ibClassId>& clsids) const
{
	return ibValueReferenceDataObject::ConvertToMetaIds(clsids, m_metaData);
}
