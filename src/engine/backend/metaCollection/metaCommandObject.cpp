#include "metaCommandObject.h"
#include "metaCommandGroupObject.h"                 // ibValueMetaObjectCommandGroup — the declared groups Group offers
#include "core/clsid.h"                             // IsReference — a command typed for an object (IsInterfaceRequired)

#include "backend/metaData.h"                       // ibMetaData::GetAnyArrayObject
#include "backend/session/session.h"                // ibSession::EditModuleManagerFor
#include "backend/moduleManager/moduleManager.h"    // ibValueModuleManager — holds the command's module (FindSharedModule)
#include "backend/backend_form.h"                   // ibBackendValueForm + formWrapper::cast_value

//***********************************************************************
//*                            Command object                          *
//***********************************************************************

ibValueMetaObjectCommand::ibValueMetaObjectCommand(const ibString& name, const ibString& synonym, const ibString& comment)
	: ibValueMetaObject(name, synonym, comment)
{
}

// One handler shape for object and general commands (docs/private/command-arc.md §6):
//   Procedure CommandProcessing(CommandParameter, ExecuteParameters)
void ibValueMetaObjectCommand::GetStandartProcedures(ibStandartProcedureList& list, const ibStandartProcedureKind kind) const
{
	if (kind == ibStandartProcedureKind::Manager) {
		list.SetDefaultProcedure(ibT("CommandProcessing"), ibContentHelper::eProcedureHelper,
			{ ibT("CommandParameter"), ibT("ExecuteParameters") });
	}
}

//***********************************************************************
//*        lifecycle — forward to the inner module (own load/save)      *
//***********************************************************************

bool ibValueMetaObjectCommand::OnCreateMetaObject(ibMetaData* metaData, int flags)
{
	if (!ibValueMetaObject::OnCreateMetaObject(metaData, flags))
		return false;
	return (*m_propertyCommandModule)->OnCreateMetaObject(metaData, flags);
}

bool ibValueMetaObjectCommand::OnLoadMetaObject(ibMetaData* metaData)
{
	if (!(*m_propertyCommandModule)->OnLoadMetaObject(metaData))
		return false;
	return ibValueMetaObject::OnLoadMetaObject(metaData);
}

bool ibValueMetaObjectCommand::OnSaveMetaObject(int flags)
{
	if (!(*m_propertyCommandModule)->OnSaveMetaObject(flags))
		return false;
	return ibValueMetaObject::OnSaveMetaObject(flags);
}

bool ibValueMetaObjectCommand::OnDeleteMetaObject()
{
	if (!(*m_propertyCommandModule)->OnDeleteMetaObject())
		return false;
	return ibValueMetaObject::OnDeleteMetaObject();
}

bool ibValueMetaObjectCommand::OnBeforeRunMetaObject(int flags)
{
	// BEFORE = register, as a job's: the module puts itself into the module storage (and, in the studio, into the
	// studio's manager — compiled there, so the Syntax check reads it) — ibValueMetaObjectManagerModule.
	if (!(*m_propertyCommandModule)->OnBeforeRunMetaObject(flags))
		return false;
	return ibValueMetaObject::OnBeforeRunMetaObject(flags);
}

bool ibValueMetaObjectCommand::OnAfterRunMetaObject(int flags)
{
	if (!(*m_propertyCommandModule)->OnAfterRunMetaObject(flags))
		return false;
	return ibValueMetaObject::OnAfterRunMetaObject(flags);
}

bool ibValueMetaObjectCommand::OnBeforeCloseMetaObject()
{
	// The module withdraws itself from the storage and the studio's manager (ibValueMetaObjectManagerModule).
	if (!(*m_propertyCommandModule)->OnBeforeCloseMetaObject())
		return false;
	return ibValueMetaObject::OnBeforeCloseMetaObject();
}

bool ibValueMetaObjectCommand::OnAfterCloseMetaObject()
{
	if (!(*m_propertyCommandModule)->OnAfterCloseMetaObject())
		return false;
	return ibValueMetaObject::OnAfterCloseMetaObject();
}

//***********************************************************************
//*     the global call, OVERRIDDEN: a command RUNS its handler         *
//***********************************************************************

bool ibValueMetaObjectCommand::Execute(ibInterfaceCommandType /*cmdType*/, ibBackendValueForm* srcForm, ibValue* commandParameter) const
{
	// The right to use it is asked here, where every road to the handler comes: a section, a form's button, an address, an
	// id a client sent. It was declared on the role and asked by nobody.
	if (!AccessRight_Use())
		ibBackendAccessException::Error(ibString::Format(_("running command '%s'"), GetSynonym()));

	// The handler runs in the command's module as the session has it — a manager module, registered and compiled with
	// the session's modules and held by its manager (the road a job's module takes, RunScheduledJobBody). Not a module
	// made for the one call: a lambda the handler gives away is called after it returns, on this module (#837).
	const ibValueMetaObjectManagerModule* const commandModule = GetCommandModule();
	ibValueModuleManager* const moduleManager = ibSession::EditModuleManagerFor(m_metaData);
	ibValueModuleManager::ibValueModuleUnit* const unit =
		moduleManager != nullptr && commandModule != nullptr ? moduleManager->FindSharedModule(commandModule) : nullptr;
	if (unit == nullptr)
		ibBackendException::Error(_("the command module is not registered in this session"));

	//   CommandParameter = what the command runs on (caller-supplied); ExecuteParameters = the source form.
	ibValue cmdParam  = commandParameter ? *commandParameter : ibValue();
	ibValue execParam = srcForm ? ibValue(formWrapper::inl::cast_value(srcForm)) : ibValue();
	unit->ExecAsProc(ibT("CommandProcessing"), cmdParam, execParam);
	return true;
}

// ibBackendCommandSender — a GROUP command hops INTO its sub-commands (a section resolves its own inner ids).
// The returned value is itself command-capable, so ResolveCommandPath keeps climbing. A plain leaf has no sub and
// the walk terminates on THIS command (its leaf value is run / read by the caller). Mirror of a source hop.
bool ibValueMetaObjectCommand::GetCommandByHop(const ibCommandHop& hop, ibValue& out)
{
	for (ibValueMetaObjectCommand* sub : GetSubCommands())
		if (sub != nullptr && sub->GetAppMetaId() == hop.m_id) {
			out = static_cast<const ibValue*>(sub);   // const-ref to the sub-command — itself command-capable
			return true;
		}
	return false;
}

//***********************************************************************
//*          the group — where a section shows the command              *
//***********************************************************************

// ⭐ ONE NUMBER SAYS WHICH GROUP, AND IT IS A NUMBER THE GROUP ALREADY HAS. A platform group's is its area
// (ibInterfaceCommandSection, 100 to 153); a declared group's is its metaId. The application root takes
// defaultMetaId (1000) and every other object is numbered after it, so the two ranges cannot meet — and
// ibPropertyChoiceList defines a choice's id as exactly these two kinds of number. Nothing is minted for it.
//
// The value is read RAW here, not through GetValueAsInteger: that one refills the whole list to check the
// number is still in it, and a section asks this of every command it includes.
const ibValueMetaObjectCommandGroup* ibValueMetaObjectCommand::GetCommandGroup() const
{
	if (m_metaData == nullptr)
		return nullptr;
	long long key = ibNOT_FOUND;   // whole: a declared group's is its application's metaId
	m_propertyGroup->GetValue().GetNumber().ToInt(key);
	// A platform group — the usual case — is answered without looking anything up.
	for (const ibInterfaceCommandSection area : g_platformCommandGroups)
		if (key == area)
			return nullptr;
	const ibValueMetaObjectCommandGroup* group =
		m_metaData->FindAnyObjectByFilter<ibValueMetaObjectCommandGroup>(key, g_metaCommandGroupCLSID);
	return group != nullptr && !group->IsDeleted() ? group : nullptr;
}

ibInterfaceCommandSection ibValueMetaObjectCommand::GetCommandSection() const
{
	long long key = ibNOT_FOUND;   // whole: a declared group's is its application's metaId
	m_propertyGroup->GetValue().GetNumber().ToInt(key);
	for (const ibInterfaceCommandSection area : g_platformCommandGroups)
		if (key == area)
			return area;
	return ibInterfaceCommandSection_Default;   // a declared group, or one that is gone — see the header
}

// ⭐ A SHARED COMMAND FILED UNDER A GROUP OF THE FORM COMMAND BAR IS REACHED FROM FORMS, not from a section: it
// stands in that group's submenu on every form of the object its ParameterType names. Reported as "in no section"
// it read as "nobody can open it" about a print command that was one click away (measured 2026-09-22, the first
// shared command filed under Print).
//
// ⚠ ONLY WHEN IT IS TYPED FOR SOMETHING. The forms it stands on are those of the objects its ParameterType names;
// left with the default String it names none, stands on no form and in no section — and is exactly the command
// the audits exist to report (the audit, 2026-09-22).
bool ibValueMetaObjectSharedCommand::IsInterfaceRequired() const
{
	const ibValueMetaObjectCommandGroup* group = GetCommandGroup();
	if (group == nullptr || group->GetCategory() != ibCommandGroupCategory_FormCommandBar)
		return true;
	return !GetParameterType().ContainKind(ibClassKind_Reference);
}

// THE CHOICES OF «Group», in the order a section shows them: the platform's groups first, then the declared
// ones, each labelled «panel.group» — the way a person reads where the command will stand.
bool ibValueMetaObjectCommand::FillGroupList(ibPropertyList* prop)
{
	// ⭐ A PLATFORM GROUP IS NAMED BY ITS ENUMERATION NAME (Important, Normal, Create, Reports, Service), the same in
	// every language; its caption is the label. It was named by the caption, so a caller of another language than the
	// studio's could not say it: an assistant sending "Form command bar.Print" to a studio speaking Ukrainian was refused
	// with the Ukrainian list (2026-12-17).
	ibValuePtr<ibValueEnumInterfaceCommandSection> areas = ibValue::CreateObject<ibValueEnumInterfaceCommandSection>();
	for (const ibInterfaceCommandSection area : g_platformCommandGroups) {
		ibString name;
		for (unsigned int idx = 0; idx < areas->GetEnumCount() && name.IsEmpty(); idx++)
			if (areas->GetEnumValue(idx) == area)
				name = areas->GetEnumName(idx);
		prop->AppendItem(name, ibCommandGroupLabel(area), area, ibCommandGroupPicture(area));
	}

	if (m_metaData == nullptr)
		return true;
	for (ibValueMetaObjectCommandGroup* group : m_metaData->GetAnyArrayObject<ibValueMetaObjectCommandGroup>(g_metaCommandGroupCLSID)) {
		if (group == nullptr || group->IsDeleted())
			continue;
		// The group's own picture when it has one — the one it will stand with; otherwise the kind's.
		prop->AppendItem(group->GetName(), group->GetLabel(), group->GetAppMetaId(),
			group->IsEmptyPicture() ? ibPictureDescription(group->GetClassType()) : group->GetPictureDesc(), group);
	}
	return true;
}

//***********************************************************************
//*                          load & save from DB                        *
//***********************************************************************

bool ibValueMetaObjectCommand::ReadData(const ibDataNode& node)
{
	if (!ibValueMetaObject::ReadData(node))
		return false;

	m_propertyCommandModule->SetNodeValue(node.GetProperty(m_propertyCommandModule->GetName()));
	m_propertyGroup->SetNodeValue(node.GetProperty(m_propertyGroup->GetName()));
	m_propertyPicture->SetNodeValue(node.GetProperty(m_propertyPicture->GetName()));
	m_propertyTooltip->SetNodeValue(node.GetProperty(m_propertyTooltip->GetName()));
	m_propertyShortcut->SetNodeValue(node.GetProperty(m_propertyShortcut->GetName()));
	m_propertyModifiesData->SetNodeValue(node.GetProperty(m_propertyModifiesData->GetName()));
	m_propertyParamType->SetNodeValue(node.GetProperty(m_propertyParamType->GetName()));
	return true;
}

bool ibValueMetaObjectCommand::WriteData(ibDataNode& node) const
{
	if (!ibValueMetaObject::WriteData(node))
		return false;

	node.SetProperty(m_propertyCommandModule->GetName(),   m_propertyCommandModule->GetNodeValue());
	node.SetProperty(m_propertyGroup->GetName(),           m_propertyGroup->GetNodeValue());
	node.SetProperty(m_propertyPicture->GetName(),         m_propertyPicture->GetNodeValue());
	node.SetProperty(m_propertyTooltip->GetName(),         m_propertyTooltip->GetNodeValue());
	node.SetProperty(m_propertyShortcut->GetName(),        m_propertyShortcut->GetNodeValue());
	node.SetProperty(m_propertyModifiesData->GetName(),    m_propertyModifiesData->GetNodeValue());
	node.SetProperty(m_propertyParamType->GetName(),       m_propertyParamType->GetNodeValue());
	return true;
}

//***********************************************************************
//*                        Register in runtime                          *
//***********************************************************************

METADATA_TYPE_REGISTER(ibValueMetaObjectCommand,       "Command",       g_metaCommandCLSID);          // under an object (plain, like Form)
METADATA_TYPE_REGISTER(ibValueMetaObjectSharedCommand, "SharedCommand", g_metaSharedCommandCLSID);   // application-level (like SharedForm)

// the command interface-area enum — one line makes it a script value, a dropdown and a serialisable property
ENUM_TYPE_REGISTER(ibValueEnumInterfaceCommandSection, "CommandInterfaceArea", enum_to_clsid("EN_CIAR"));
