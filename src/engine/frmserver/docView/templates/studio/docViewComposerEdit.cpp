#include "docViewComposerEdit.h"

#include "backend/backend_type.h"                        // GetTypesByFilter — what a parameter may be given
#include "backend/compiler/scriptCheck.h"                // ibCheckExpression — a parameter's expression, compiled, not run
#include "backend/metaData.h"
#include "backend/metaCollection/metaTemplateObject.h"   // the composer — its description, its application
#include "backend/query/queryConstructorModel.h"         // ibQueryFieldsOfText — the fields its query offers
#include "backend/query/queryableFactory.h"              // a list's main table — its descriptor
#include "backend/srcDataObject.h"                       // …which describes itself (ibSourceExplorer)
#include "backend/backend_composition.h"                 // ibWriteCompositionText / ibReadCompositionText — what its file holds
#include "core/description/compositionDescription.h"     // ibCompositionDescriptionMemory — the node form
#include "core/serialize/dataBuilder.h"
#include "frmserver/client/clientFrame.h"                // ibClientFrame::ChooseValue — a cell's value, chosen by the frame
#include "frmserver/win/dlgs/settings/settingsRequest.h" // ibWriteSettingsField / References / Classes
#include "queryConstructorRequest.h"                      // ibFetchQueryConstructorRequest — the query constructor over its query

#include <vector>

namespace {

// WHAT A QUERY TEXT OFFERS — written as the settings windows' questions write it (ComposerSettings: no Id, a field of a
// parsed text stands behind no attribute), with the parser's complaint when it offers none — and the classes its type
// cells name (Classes): the fields', the composition's `parameters`' and the primitive kinds, a new parameter being a
// String before anybody chose its type (2026-10-29: every cell read <any>).
void WriteQueryFields(ibDataNode& into, const ibString& text, const ibMetaData* metaData,
	const std::vector<ibParameterDescription>& parameters = {})
{
	ibString error;
	ibDataNode& fields = into.Child(ibProtocol::ibView::ibComposer::Fields);
	std::vector<ibTypeDescription> types;
	for (const ibQueryConstructorField& field : ibQueryFieldsOfText(text, metaData, &error)) {
		ibWriteSettingsField(fields, field.m_name, field.m_caption, ibNOT_FOUND, field.m_type, field.m_available,
			ibPictureDescription(), metaData);
		types.push_back(field.m_type);
	}
	ibWriteSettingsReferences(into.Child(ibProtocol::ibView::ibComposer::References), types, metaData);
	ibWriteSettingsParameterTypes(into.Child(ibProtocol::ibView::ibComposer::ParameterTypes), text, types, metaData);
	if (!error.IsEmpty())
		into.SetValue(ibProtocol::ibView::ibComposer::Error, error);

	for (const ibParameterDescription& parameter : parameters)
		types.push_back(parameter.m_type);
	ibTypeDescription primitives;
	for (const ibValueTypes kind : { ibValueTypes::TYPE_BOOLEAN, ibValueTypes::TYPE_NUMBER, ibValueTypes::TYPE_DATE,
			ibValueTypes::TYPE_STRING })
		primitives.AppendMetaType(kind);
	types.push_back(primitives);
	ibWriteSettingsClasses(into.Child(ibProtocol::ibView::ibComposer::Classes), types, metaData);
}


// WHAT A DYNAMIC LIST OFFERS — the desktop's list settings window's answer (ibListSettingsPanel::BindFieldSource): the
// fields of the table the list IS, and what its query adds on top; a name the table already offers is not added twice.
void WriteListSourceFields(ibDataNode& into, const ibAppMetaId& mainTable, const ibString& text, const ibMetaData* metaData)
{
	ibDataNode& fields = into.Child(ibProtocol::ibView::ibComposer::Fields);
	std::vector<ibTypeDescription> types;
	std::vector<ibString> names;

	ibQueryableFactory* const factory = metaData != nullptr ? metaData->GetSourceFactory() : nullptr;
	if (const ibQueryableSourceDescriptor* const descriptor = (factory != nullptr && mainTable.IsOk())
		? factory->ResolveDescriptorById(mainTable) : nullptr) {
		// …asked with no text, the query the main table writes for itself (Text): what "Arbitrary query" ticked over no
		// text starts from in the list settings window (Max, 2026-12-07: ticked, the query was not generated).
		if (text.IsEmpty())
			into.SetValue(ibProtocol::ibView::ibComposer::Text, ibQueryTextOfSource(descriptor));
		ibSourceDataObject::ibSourceExplorer explorer;
		descriptor->FillSourceExplorer(explorer);
		for (unsigned int i = 0; i < explorer.GetHelperCount(); ++i) {
			const ibSourceDataObject::ibSourceExplorer* const node = explorer.GetHelper(i);
			if (!node || node->IsTableSection())
				continue;
			ibWriteSettingsField(fields, node->GetSourceName(), node->GetSourceSynonym(),
				node->GetSourceId(), node->GetTypeValueDesc(),
				node->GetColumn() == nullptr || node->GetColumn()->IsAvailable(), node->GetSourcePicture(), metaData);
			types.push_back(node->GetTypeValueDesc());
			names.push_back(node->GetSourceName());
		}
	}

	ibString error;
	if (!text.IsEmpty()) {
		for (const ibQueryConstructorField& field : ibQueryFieldsOfText(text, metaData, &error)) {
			bool already = false;
			for (const ibString& name : names)
				already = already || name.IsSameAs(field.m_name, false);
			if (already)
				continue;
			ibWriteSettingsField(fields, field.m_name, field.m_caption, ibNOT_FOUND, field.m_type, field.m_available,
				ibPictureDescription(), metaData);
			types.push_back(field.m_type);
		}
	}
	ibWriteSettingsReferences(into.Child(ibProtocol::ibView::ibComposer::References), types, metaData);
	if (!error.IsEmpty())
		into.SetValue(ibProtocol::ibView::ibComposer::Error, error);
}

} // namespace

// ----------------------------------------------------------------------------
// ibComposerCompositionView implementation
// ----------------------------------------------------------------------------

void ibComposerCompositionView::OnDraw(ibDataNode& frame)
{
	const ibValueMetaObjectTemplate* const metaComposer =
		GetDocument()->ConvertMetaObjectToType<ibValueMetaObjectTemplate>();
	if (metaComposer == nullptr)
		return;

	// Read-only where the application may not be edited — the desktop's panel took SetReadOnly(ibDOC_READONLY).
	ibDataNode& state = frame.Child(ibProtocol::ibView::State);
	state.SetValue(ibProtocol::ibView::ibComposer::ReadOnly, !metaComposer->IsEditable());

	const ibCompositionDescription& composition = metaComposer->GetTemplateDesc().GetCompositionDesc();
	ibDataNode written;
	ibCompositionDescriptionMemory::WriteNode(written, composition);

	// ⭐ WHAT ITS QUERY OFFERS IS WORKED OUT ONCE A COMPOSITION AND A VERSION OF THE APPLICATION, asked here as the tree's rows
	// and a form's are: the query is parsed and its sources looked up for it, and the tab is drawn with every frame. Worked
	// out for each, it was half of what the studio did while an application was being built with a report open (2026-12-25).
	const ibMetaData* const metaData = metaComposer->GetMetaData();
	const unsigned int version = metaData != nullptr ? metaData->GetFactoryCountChanges() : 0;
	if (m_fieldsVersion != version || !(m_composition == written)) {
		m_fields = ibDataNode();
		WriteQueryFields(m_fields, composition.m_query, metaData, composition.m_parameters);
		m_fieldsVersion = version;
		m_composition = written;
	}

	frame.Child(ibProtocol::ibView::ibComposer::Composition) = written;
	for (const auto& field : m_fields.Fields())
		frame.AddField(field.first, field.second);
}

bool ibComposerCompositionView::Fetch(const ibDataNode& request, ibDataNode& response)
{
	const ibValueMetaObjectTemplate* const metaComposer =
		GetDocument()->ConvertMetaObjectToType<ibValueMetaObjectTemplate>();
	return metaComposer != nullptr
		&& (ibFetchQueryConstructorRequest(request, response, metaComposer->GetMetaData())
		    || ibFetchComposerRequest(request, response, metaComposer->GetMetaData()));
}

bool ibComposerCompositionView::OnClientEvent(ibProtocol::ibEvent::ibKind event, const ibDataNode& args)
{
	ibMetaDocument* const document = GetDocument();
	ibValueMetaObjectTemplate* const metaComposer = document->ConvertMetaObjectToType<ibValueMetaObjectTemplate>();
	if (metaComposer == nullptr || !metaComposer->IsEditable())
		return false;

	switch (event) {
	case ibProtocol::ibEvent::ibKind::Input:
		document->Modify(true);
		return true;
	case ibProtocol::ibEvent::ibKind::Change: {
		const auto node = args.FindChild(ibProtocol::ibView::ibComposer::Composition);
		ibCompositionDescription composition;
		if (!node || !ibCompositionDescriptionMemory::ReadNode(*node, composition))
			return false;
		// Where the desktop's panel wrote — the composer's own description — and the application modified
		// (ibComposerEditor::MarkModified).
		metaComposer->SetTemplateDesc(composition);
		document->Modify(true);
		return true;
	}
	case ibProtocol::ibEvent::ibKind::Select:
		// A CELL'S "..." — a parameter's value, a condition's right side: chosen by the frame, through the composer's
		// application (ibClientFrame::ChooseValue).
		ibClientFrame::GetFrame()->ChooseValue(args, metaComposer->GetMetaData());
		return true;
	default:
		return false;
	}
}

// ----------------------------------------------------------------------------
// ibFetchComposerRequest
// ----------------------------------------------------------------------------

bool ibFetchComposerRequest(const ibDataNode& request, ibDataNode& response, const ibMetaData* metaData)
{
	switch (static_cast<ibProtocol::ibView::ibComposer::ibRequest>(request.GetValue<std::int32_t>(ibProtocol::ibView::ibComposer::Kind))) {
	case ibProtocol::ibView::ibComposer::ibRequest::Fields:
		WriteQueryFields(response, request.GetValue<ibString>(ibProtocol::ibView::ibComposer::Text), metaData);
		return true;
	case ibProtocol::ibView::ibComposer::ibRequest::Expand: {
		std::vector<ibAppMetaId> targets;
		if (const auto listed = request.FindField(ibProtocol::ibView::ibComposer::Targets)) {
			if (listed->Kind() == ibDataKind::Array)
				for (const ibDataValue& id : listed->AsArray())
					targets.push_back(id.AsInt());
		}
		ibWriteSettingsTargetFields(response.Child(ibProtocol::ibView::ibComposer::Expanded), response.Child(ibProtocol::ibView::ibComposer::References),
			targets, metaData);
		return true;
	}
	case ibProtocol::ibView::ibComposer::ibRequest::Source:
		WriteListSourceFields(response, request.Has(ibProtocol::ibView::ibComposer::Id)
			? request.GetValue<ibAppMetaId>(ibProtocol::ibView::ibComposer::Id) : ibAppMetaId(),
			request.GetValue<ibString>(ibProtocol::ibView::ibComposer::Text), metaData);
		return true;
	case ibProtocol::ibView::ibComposer::ibRequest::Types: {
		// What the desktop's type picker over a parameter offered — what a reference-shaped field may hold, asked of the
		// application when the "..." is pressed; the client's picker shows only what the server offered.
		std::vector<ibClassId> offered;
		ibBackendTypeApplicationFactory::GetTypesByFilter(ibSelectorDataType::ibSelectorDataType_reference, metaData, offered);
		ibTypeDescription types;
		std::vector<ibDataValue> ids;
		for (const ibClassId& clsid : offered) {
			types.AppendMetaType(clsid);
			ids.push_back(ibDataValue::String(ibString::Format(ibT("%llu"), static_cast<unsigned long long>(clsid))));
		}
		response.AddField(ibProtocol::ibView::ibComposer::Types, ibDataValue::Array(ids));
		ibWriteSettingsClasses(response.Child(ibProtocol::ibView::ibComposer::Classes), { types }, metaData);
		return true;
	}
	case ibProtocol::ibView::ibComposer::ibRequest::Check: {
		// The engine's check, as an MCP tool or a plugin has it (ibCheckScript's road): its first refusal, in its words.
		const std::vector<ibDiagnostic> refused =
			ibCheckExpression(request.GetValue<ibString>(ibProtocol::ibView::ibComposer::Text), metaData);
		if (!refused.empty())
			response.SetValue(ibProtocol::ibView::ibComposer::Error, refused.front().m_message);
		return true;
	}
	// ⭐ A SCHEMA'S FILE IS THE TEXT CODE WRITES AND READS, so one kept by the window opens in a script and the other way round.
	case ibProtocol::ibView::ibComposer::ibRequest::Save: {
		const auto held = request.FindChild(ibProtocol::ibView::ibComposer::Composition);
		ibCompositionDescription composition;
		if (!held || !ibCompositionDescriptionMemory::ReadNode(*held, composition))
			return false;
		response.SetValue(ibProtocol::ibView::ibComposer::Text, ibWriteCompositionText(composition, metaData));
		return true;
	}
	case ibProtocol::ibView::ibComposer::ibRequest::Load: {
		try {
			ibCompositionDescriptionMemory::WriteNode(response.Child(ibProtocol::ibView::ibComposer::Composition),
				ibReadCompositionText(request.GetValue<ibString>(ibProtocol::ibView::ibComposer::Text)));
		}
		catch (const ibCoreException& error) {   // …no JSON, or none of a schema's
			response.SetValue(ibProtocol::ibView::ibComposer::Error, error.GetErrorDescription());
		}
		return true;
	}
	default:
		return false;
	}
}
