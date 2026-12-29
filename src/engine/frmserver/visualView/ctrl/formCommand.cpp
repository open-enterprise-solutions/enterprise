////////////////////////////////////////////////////////////////////////////
//	Description : form-local command (an event; registry slot on a form)
////////////////////////////////////////////////////////////////////////////

#include "formCommand.h"
#include "form.h"

#include "backend/system/value/valueType.h"   // SYSTEM_TYPE_REGISTER
#include "core/serialize/dataBuilder.h"     // ibDataNode (property serialize)

ibFormCommandValue::ibFormCommandValue(ibValueForm* ownerForm)
	: m_ownerForm(ownerForm),
	  m_commandId(ownerForm != nullptr ? ownerForm->NextFormCommandId() : ibFormId())
{
	// A form command is RUN by name (its Action event); a script reads and writes its properties (ThisForm.Commands) as a
	// bar entry's — through the gate, where OnPropertyChanging keeps its name unique.
	m_members.Bind(this, &ibFormCommandValue::FillLayerProperties);
}

ibValueFrame* ibFormCommandValue::GetOwnerFrame() const
{
	return m_ownerForm;   // the owner form IS a frame — its metadata feeds the base
}

bool ibFormCommandValue::IsEditable() const
{
	return m_ownerForm != nullptr ? m_ownerForm->IsEditable() : true;
}

bool ibFormCommandValue::OnPropertyChanging(ibProperty* property, const ibVariant& newValue)
{
	// Name must stay a name, UNIQUE among the form's commands — exactly as ibValueCommandBarItem guards its own Name.
	if (property == m_propertyName && (newValue.GetString().IsEmpty() ||
		(m_ownerForm != nullptr && !m_ownerForm->IsFormCommandNameUnique(newValue.GetString(), this))))
		return false;
	return true;
}

void ibFormCommandValue::OnPropertyChanged(ibProperty* property, const ibVariant& oldValue, const ibVariant& newValue)
{
	if (property == m_propertyName && m_ownerForm != nullptr)
		m_ownerForm->InvalidateNames();
	ibValueLayerObject::OnPropertyChanged(property, oldValue, newValue);
}

bool ibFormCommandValue::WriteProperty(ibDataNode& node) const
{
	node.SetValue(ibT("CommandId"), m_commandId);   // form-unique id (not a property)
	// Each own property + the Action event by hand — the base only serializes ATTACHED objects.
	node.SetProperty(m_propertyName->GetName(),    m_propertyName->GetNodeValue());
	node.SetProperty(m_propertyCaption->GetName(), m_propertyCaption->GetNodeValue());
	node.SetProperty(m_propertyPicture->GetName(), m_propertyPicture->GetNodeValue());
	node.SetProperty(m_propertyShortcut->GetName(), m_propertyShortcut->GetNodeValue());
	node.SetProperty(m_propertyModifiesData->GetName(), m_propertyModifiesData->GetNodeValue());
	node.SetProperty(m_eventCommand->GetName(),    m_eventCommand->GetNodeValue());
	return ibPropertyObject::WriteProperty(node);
}

bool ibFormCommandValue::ReadProperty(const ibDataNode& node)
{
	m_commandId = node.GetValue<ibFormId>(ibT("CommandId"));
	m_propertyName->SetNodeValue(node.GetProperty(m_propertyName->GetName()));
	m_propertyCaption->SetNodeValue(node.GetProperty(m_propertyCaption->GetName()));
	m_propertyPicture->SetNodeValue(node.GetProperty(m_propertyPicture->GetName()));
	m_propertyShortcut->SetNodeValue(node.GetProperty(m_propertyShortcut->GetName()));
	m_propertyModifiesData->SetNodeValue(node.GetProperty(m_propertyModifiesData->GetName()));   // none in a form saved before: off
	m_eventCommand->SetNodeValue(node.GetProperty(m_eventCommand->GetName()));
	return ibPropertyObject::ReadProperty(node);
}

// Registered so GetClassName / GetClassType resolve (a runtime property object the inspector shows must be
// registered). SYSTEM type: no ctor, never created by the factory — the form builds it programmatically.
SYSTEM_TYPE_REGISTER(ibFormCommandValue, "FormCommandValue");
