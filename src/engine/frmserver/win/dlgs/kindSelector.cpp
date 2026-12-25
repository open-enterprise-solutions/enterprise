#include "kindSelector.h"

#include <algorithm>   // std::find_if — only a kind offered comes back

#include "backend/backend_mainFrame.h"
#include "backend/metaData.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/session/session.h"
#include "core/serialize/dataBuilder.h"
#include "core/stringUtils.h"

#include "protocol/protocol.h"   // ibProtocol::ibRequest::ibKind::ObjectKind
#include "protocol/protocolStudio.h"   // ibProtocol::ibRequest::ibObjectKind

ibDialogSelectKind::ibDialogSelectKind(ibMetaData* metaData, const ibClassId& clsid, ibValueMetaObject* parent, const ibString& caption) :
	m_metaData(metaData), m_clsid(clsid), m_parent(parent), m_caption(caption)
{
}

void ibDialogSelectKind::AppendKind(const ibString& name, const ibString& label, int id)
{
	ibNameRequest request;
	request.m_clsid = m_clsid;
	request.m_prefix = name;
	request.m_forConstructor = true;
	m_listChoice.emplace_back(m_metaData->GetNewName(m_parent, request), label, id);
}

bool ibDialogSelectKind::ShowModal(int& chosen)
{
	ibBackendDocFrame* const frame = ibSession::CurrentFrame();
	if (frame == nullptr || m_listChoice.empty())
		return false;

	// The window as the desktop's fills it — its title and a radio button per kind; the name the window writes on picking
	// one (OnKindChanged) goes with each, the metadata being the server's.
	ibDataNode request;
	request.SetValue(ibProtocol::ibRequest::Kind, static_cast<std::int32_t>(ibProtocol::ibRequest::ibKind::ObjectKind));
	request.SetValue(ibProtocol::ibRequest::ibObjectKind::Caption, m_caption);
	for (const ibChoiceData& choice : m_listChoice) {
		ibDataNode& item = request.AddChild(0, 0);
		item.SetValue(ibProtocol::ibRequest::ibObjectKind::Id, static_cast<std::int32_t>(choice.m_value));
		item.SetValue(ibProtocol::ibRequest::ibObjectKind::Caption, choice.m_label);
		item.SetValue(ibProtocol::ibRequest::ibObjectKind::Name, choice.m_name);
	}

	// Cancelled — answered with no Id: a generic form's kind is wxNOT_FOUND, so no kind is the only word for it.
	ibDataNode response;
	if (!frame->Request(request, response) || !response.FindField(ibProtocol::ibRequest::ibObjectKind::Id))
		return false;

	// Only what was offered can come back.
	chosen = response.GetValue<std::int32_t>(ibProtocol::ibRequest::ibObjectKind::Id);
	const auto offered = std::find_if(m_listChoice.begin(), m_listChoice.end(),
		[chosen](const ibChoiceData& choice) { return choice.m_value == chosen; });
	if (offered == m_listChoice.end())
		return false;

	// …and the texts — a name the window would not have let through (OnTextEnter cut it) is the kind's.
	m_name = response.GetValue<ibString>(ibProtocol::ibRequest::ibObjectKind::Name);
	if (m_name.IsEmpty() || stringUtils::FindFirstNotOfName(m_name) != ibNOT_FOUND)
		m_name = offered->m_name;
	m_synonym = response.GetValue<ibString>(ibProtocol::ibRequest::ibObjectKind::Synonym);
	m_comment = response.GetValue<ibString>(ibProtocol::ibRequest::ibObjectKind::Comment);
	return true;
}
