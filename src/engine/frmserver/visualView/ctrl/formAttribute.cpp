////////////////////////////////////////////////////////////////////////////
//	Description : form-local typed source attribute (registry slot on a form)
////////////////////////////////////////////////////////////////////////////

#include "formAttribute.h"
#include "formAddedColumn.h"
#include "formCommand.h"
#include "form.h"

#include "backend/metaCollection/partial/commonObject.h"   // ibSourceDataObject
#include "core/serialize/dataBuilder.h"
#include "backend/system/value/valueType.h"                 // ibValueTypeDescription::AdjustValue
#include "core/description/compositionDescription.h"        // ibCompositionDescription (list settings form)
#include "backend/tabularModel.h"                        // ibValueModel (table-source check)
#include "backend/choiceHolder.h"                        // ibChoiceHolder — where a bound field stands (GetChoiceHolder)
#include "core/description/typeDescription.h"                          // ibTypeDescription::GetFirstClsid (value materialise)
#include "backend/system/systemManager.h"                    // ibValueSystemFunction::Message — the filling check reports
#include "backend/metaData.h"                                // GetTypeCtor
#include "backend/objCtor.h"                                 // ibCtorMetaValueType / ibCtorObjectMetaType
#include "backend/appData.h"                                 // ibApplicationInstance::GetActiveMetaData (metadata fallback)
#include "backend/metadataApplication.h"                     // ibMetaDataApplicationBase : ibMetaData (upcast)
#include "core/clsid.h"
#include "backend/metaCollection/metaFormObject.h"            // ibValueMetaObjectFormBase::SaveFormData — the live form back into its blob
#include "frmserver/frmserver_exception.h"                    // ibFrmServerException — a module asked for an attribute it cannot have
#include "protocol/protocolStudio.h"   // ibProtocol::ibView::ibFormDesigner
#include "backend/metaCollection/partial/tabularSection/tabularSection.h"   // the section an added column is given to


//*********************************************************************************************
//*   ibValueForm attribute store / path resolve (relocated here from form.cpp)              *
//*********************************************************************************************

bool ibValueForm::ReadAttributes(const ibDataNode& node)
{
	// An OBJECT form reconstructs its MAIN in the ctor (name List/Object + Type derive from the source, id
	// stable); a SHARED form has NO source, so its main can only come from the blob. So: KEEP a ctor-built
	// main and REPLACE the rest; when there is NO ctor main, ADOPT the blob's main (with its Main flag) —
	// otherwise a sourceless form loses its primary attribute on copy AND on a plain load. Never two mains.
	bool hasMain = false;
	for (auto it = m_attributes.begin(); it != m_attributes.end(); ) {
		if ((*it)->IsMain()) { hasMain = true; ++it; }
		else { DropAttributeBinds(*it); it = m_attributes.erase(it); }
	}

	if (auto attrsNode = node.FindChild(ibProtocol::ibView::ibFormDesigner::Attributes)) {
		for (const ibDataNode& attrNode : attrsNode->Children()) {
			const bool isMain = attrNode.GetValue<bool>(ibProtocol::ibView::ibFormDesigner::Main);
			if (isMain && hasMain) {
				// The source-reconstructed main wins — never load a second one. ⭐ …BUT IT TAKES BACK ITS CHILDREN:
				// what the form stored of it — a list's query, filter and order — is read into the value the source
				// made, which keeps its own source (ibValueDynamicList::ReadProperty). Skipped whole, the author's
				// settings of a list form's List were written on every save and read on none (2026-10-28).
				// An object is no property object and has nothing here to take back.
				if (ibPropertyObject* held = GetMainAttribute()->GetValueAsProperty())
					held->ReadProperty(attrNode);
				// …and the columns it adds to its object's sections, which the description keeps (#785).
				GetMainAttribute()->m_attribute->ReadAddedColumns(attrNode);
				GetMainAttribute()->ApplyAddedColumns();
				continue;
			}
			ibValuePtr<ibFormAttributeValue> holder(new ibFormAttributeValue(this));   // builds its description
			if (!holder->ReadProperty(attrNode))   // facade: reads the attribute (incl. its Main flag) + the value
				return false;
			if (isMain) hasMain = true;   // adopted the blob's main — block any further one
			m_attributes.emplace_back(std::move(holder));
		}
	}
	return true;
}

bool ibValueForm::WriteAttributes(ibDataNode& node) const
{
	// Persist EVERY attribute, MAIN included (each entry carries its Main flag). An object form ignores the
	// stored main on load and rebuilds it from the source (see ReadAttributes), so the stored copy is just
	// redundant there; but a shared form has NO source — without the stored main it loses its primary
	// attribute on copy AND on a plain save/load. Keeping it also lets a sourceless form later be
	// reconstructed into an object form by re-homing that main onto a real object.
	ibDataNode& attrsNode = node.Child(ibProtocol::ibView::ibFormDesigner::Attributes);
	bool complete = true;
	for (const auto& av : m_attributes) {
		// One the MODULE added lives as long as the open form — it is not part of what the form was designed with.
		if (av->IsAddedByModule())
			continue;
		ibDataNode& attrNode = attrsNode.AddChild(av->GetClassType(), av->GetId());
		// WriteProperty returns false when the attribute is INCOMPLETE (a dynamic list with no
		// source picked) — FAIL the whole write so a broken definition is never persisted (the
		// form's save is refused, not silently partial). The node is still written whole: the thin
		// studio carries the form under edit as this node, and one unfinished list wiped every
		// control of it (2026-10-15).
		if (!av->WriteProperty(attrNode))
			complete = false;
	}
	return complete;
}

void ibValueForm::WireAttribute(ibFormAttributeValue* entry)
{
	// A bind is an entry in the form's maps, so it is made at once, whatever the form is in the middle of:
	// script and editor see it from here. The member surfaces (ThisForm.<attr>, ThisForm.Attributes.<attr>) are
	// refreshed with it.
	BindAttributeVariable(entry);

	InvalidateNames();
}

ibFormAttributeValue* ibValueForm::AddAttribute(const ibString& name, const ibClassId& type, const ibValue& value)
{
	// Name + Type are mandatory — an attribute is never empty. Make + attach in one step.
	return AttachAttribute(MakeAttribute(name, type, value));
}

ibFormAttributeValue* ibValueForm::AddAttribute(const ibString& name, const ibTypeDescription& typeDesc)
{
	if (name.IsEmpty() || stringUtils::FindFirstNotOfName(name) != ibNOT_FOUND || (name[0] >= ibT('0') && name[0] <= ibT('9'))) {
		ibFrmServerException::Error(_("'%s' cannot be the name of a form attribute: it takes letters, digits and "
			"the symbol \"_\", and does not start with a digit"), name);
		return nullptr;
	}
	if (const ibFormAttributeValue* taken = GetAttribute(name)) {
		ibFrmServerException::Error(_("The form already has an attribute '%s'"), taken->GetName());
		return nullptr;
	}

	// Made as every other attribute is — the form builds the entry — then typed with the whole description, and it
	// holds that description's EMPTY value: the entry was made a String, and its "" is not converted into a Number
	// (which refuses it).
	ibValuePtr<ibFormAttributeValue> holder = MakeAttribute(name);
	holder->m_attribute->SetDefaultMetaType(typeDesc);
	holder->m_attribute->SetAddedByModule(true);
	holder->SetHeldValue(holder->m_attribute->AdjustValue());
	holder->Refresh();
	return AttachAttribute(std::move(holder));
}

ibFormId ibValueForm::AddAutoAttribute(const ibString& name, const ibTypeDescription& typeDesc)
{
	// Attribute name = the control's name, made UNIQUE among the form's attributes (a pre-existing
	// same-named attribute gets a numeric suffix). Type = the control's default type desc (already
	// produced by the source-type generator — a flag Boolean, tablebox value table, else String).
	ibString uniqueName = name;
	for (unsigned int index = 0; GetAttribute(uniqueName) != nullptr; )
		uniqueName = ibString::Format(ibT("%s%u"), name, ++index);
	ibFormAttributeValue* entry = AddAttribute(uniqueName, typeDesc.GetFirstClsid(), ibValue());
	return entry != nullptr ? entry->GetId() : ibFormId();
}

ibValuePtr<ibFormAttributeValue> ibValueForm::MakeAttribute(const ibString& name, const ibClassId& type, const ibValue& value)
{
	// Build a holder UNOWNED by the form (no registry slot, no module bind yet) — the caller (the
	// visual-editor InsertAttribute command) decides when to attach it. The holder builds its own
	// description; we just configure it.
	ibValuePtr<ibFormAttributeValue> holder(new ibFormAttributeValue(this));
	holder->m_attribute->SetAttributeId(GenerateNewId());   // friend access to the private description
	holder->m_attribute->SetAttributeName(name);
	if (type != 0)   // empty → keep the attribute's own default (String); the variant resolves it
		holder->m_attribute->SetDefaultMetaType(type);

	holder->SetHeldValue(value);
	holder->Refresh();   // facade accumulates the value's own properties (if it has any)
	return holder;
}

ibFormAttributeValue* ibValueForm::AttachAttribute(ibValuePtr<ibFormAttributeValue> holder)
{
	if (holder == nullptr)
		return nullptr;
	ibFormAttributeValue* entry = holder;
	m_attributes.emplace_back(std::move(holder));   // form co-owns it (ref-counted)
	WireAttribute(entry);                            // module bind (if live) + InvalidateNames
	return entry;
}

ibValuePtr<ibFormAttributeValue> ibValueForm::DetachAttribute(ibFormAttributeValue* entry)
{
	for (auto it = m_attributes.begin(); it != m_attributes.end(); ++it) {
		if (*it == entry) {
			DropAttributeBinds(*it);                          // unbind before it leaves the form
			ibValuePtr<ibFormAttributeValue> holder = std::move(*it);
			m_attributes.erase(it);
			InvalidateNames();
			return holder;                                          // ref handed to the caller (undo stack co-owns)
		}
	}
	return nullptr;
}

ibFormAttributeValue* ibValueForm::AddMainAttribute(const ibString& name, const ibClassId& type, ibSourceDataObject* value)
{
	ibASSERT(GetMainAttribute() == nullptr);   // only ONE main per form

	// Order matters: id + name + MAIN flag + register + SEAT THE SOURCE, and only THEN set the Type.
	// A form with no creator (auto-built list form) resolves its metadata THROUGH the source object;
	// SetDefaultMetaType triggers a Type refresh that needs it, so seating the source AFTER it would
	// be too late → null metadata → crash in DoRefreshTypeDesc.
	ibValuePtr<ibFormAttributeValue> holder(new ibFormAttributeValue(this));   // builds its description
	holder->m_attribute->SetAttributeId(GenerateNewId());   // friend access to the private description
	holder->m_attribute->SetAttributeName(name);
	holder->m_attribute->SetMainAttribute(true);

	holder->SetSourceValue(value);                 // seat the source BEFORE the Type (metadata flows through it)
	holder->m_attribute->SetDefaultMetaType(type); // safe — the Type refresh sees the source's metadata
	holder->Refresh();                             // facade accumulates the value's own properties (if any)
	return AttachAttribute(std::move(holder));     // registers + wires
}

void ibValueForm::DeleteAttribute(unsigned int idx)
{
	if (idx < m_attributes.size()) {
		DropAttributeBinds(m_attributes[idx]);
		m_attributes.erase(m_attributes.begin() + idx);
		InvalidateNames();
	}
}

void ibValueForm::RemoveAttribute(ibFormAttributeValue* entry)
{
	if (std::find(m_attributes.begin(), m_attributes.end(), entry) == m_attributes.end()) {
		ibFrmServerException::Error(_("The form has no attribute '%s'"), entry->GetName());
		return;
	}
	if (!entry->IsAddedByModule()) {
		ibFrmServerException::Error(_("'%s' is an attribute the form was designed with - only one the module "
			"added with Attributes.Add can be removed"), entry->GetName());
		return;
	}
	// …and not from under a control that shows it: it would go on holding the id of nothing.
	if (const ibValueControl* control = FindControlByAttributeId(entry->GetId())) {
		ibFrmServerException::Error(_("'%s' is shown by the control '%s' - unbind the control first"),
			entry->GetName(), control->GetControlName());
		return;
	}
	DetachAttribute(entry);
}

void ibValueForm::BindAttributeVariable(ibFormAttributeValue* entry)
{
	if (entry == nullptr)
		return;
	const ibString name = entry->GetName();
	if (!name.IsEmpty())
		BindLocalVariable(name, entry->GetBindValue());   // <name> / ThisForm.<name>
	// The MAIN attribute additionally drives the exported DataSource (the form's source).
	if (entry->IsMain())
		BindExportVariable(ibT("DataSource"), entry->GetBindValue());
}

void ibValueForm::DropAttributeBinds(ibFormAttributeValue* entry)
{
	// Before the wrapper dies, remove the form-module binds that point INTO it — the local
	// (the attribute's own name) and, for the main, the exported DataSource (both seeded with
	// &m_value). Left in place they dangle and the next compile (syntax-check on close) reads
	// freed memory — see the close-after-delete-main crash. The source the wrapper held is
	// released by its dtor (SourceDecrRef); nothing else owns it, which is fine.
	if (entry == nullptr)
		return;
	UnbindVariable(entry->GetName());
	if (entry->IsMain())
		UnbindVariable(ibT("DataSource"));
}

bool ibValueForm::IsAttributeNameUnique(const ibString& name, const ibFormAttributeValue* except) const
{
	for (const auto& av : m_attributes)
		if (av != except && stringUtils::IsSameAs(av->GetName(), name))   // the rule GetAttribute finds by
			return false;
	return true;
}

ibString ibValueForm::MakeUniqueAttributeName(const ibString& base) const
{
	const ibString stem = base.IsEmpty() ? ibString(ibT("Attribute")) : base;
	if (IsAttributeNameUnique(stem))
		return stem;
	for (unsigned int n = 1; ; ++n) {
		const ibString candidate = ibString::Format(ibT("%s%u"), stem, n);
		if (IsAttributeNameUnique(candidate))
			return candidate;
	}
}

//****************************************************************************
//*                          Form commands (form-local events)               *
//****************************************************************************

ibFormId ibValueForm::NextFormCommandId() const
{
	// Form-command ids live in a HIGH range so a form-command hop id can NEVER collide with a standard action id
	// (~100+) or a metaobject/source metaId. The command walk probes an untyped hop id against the form's own
	// commands first (ExecuteValueByCommandHop case a0); a distinct id space keeps that probe unambiguous — an
	// action's id is never mistaken for a form command's, and vice versa.
	ibMetaId nextId = kFormCommandIdBase;
	for (const auto& fc : m_formCommands)
		if (fc->GetId().GetMetaId() >= nextId)
			nextId = fc->GetId().GetMetaId() + 1;
	return ibFormId(0, nextId);
}

// …in any case, as a member is found by it (`ThisForm.Commands.<name>`), and as a bar's entry is.
bool ibValueForm::IsFormCommandNameUnique(const ibString& name, const ibFormCommandValue* except) const
{
	for (const auto& fc : m_formCommands)
		if (fc != except && fc->GetName().IsSameAs(name, false))
			return false;
	return true;
}

ibString ibValueForm::MakeUniqueFormCommandName(const ibString& base) const
{
	const ibString stem = base.IsEmpty() ? ibString(ibT("Command")) : base;
	if (IsFormCommandNameUnique(stem))
		return stem;
	for (unsigned int n = 1; ; ++n) {
		const ibString candidate = ibString::Format(ibT("%s%u"), stem, n);
		if (IsFormCommandNameUnique(candidate))
			return candidate;
	}
}

ibFormCommandValue* ibValueForm::AddFormCommand(const ibString& name, const ibString& procedure)
{
	ibValuePtr<ibFormCommandValue> holder(new ibFormCommandValue(this));
	holder->SetCommandName(name);
	holder->SetProcedure(procedure);
	m_formCommands.emplace_back(holder);
	InvalidateNames();   // ThisForm.Commands.<name>
	return holder;
}

ibFormCommandValue* ibValueForm::GetFormCommand(const ibString& name) const
{
	for (const auto& fc : m_formCommands)
		if (fc->GetName() == name) return fc;
	return nullptr;
}

ibFormCommandValue* ibValueForm::FindFormCommandById(const ibFormId& id) const
{
	for (const auto& fc : m_formCommands)
		if (fc->GetId() == id) return fc;
	return nullptr;
}

void ibValueForm::DeleteFormCommand(const ibString& name)
{
	for (auto it = m_formCommands.begin(); it != m_formCommands.end(); ++it)
		if ((*it)->GetName() == name) { m_formCommands.erase(it); InvalidateNames(); return; }
}

bool ibValueForm::WriteFormCommands(ibDataNode& node) const
{
	ibDataNode& cmdsNode = node.Child(ibProtocol::ibView::ibFormDesigner::FormCommands);
	for (const auto& fc : m_formCommands) {
		ibDataNode& cmdNode = cmdsNode.AddChild(fc->GetClassType(), fc->GetId());
		fc->WriteProperty(cmdNode);
	}
	return true;
}

bool ibValueForm::ReadFormCommands(const ibDataNode& node)
{
	m_formCommands.clear();
	if (auto cmdsNode = node.FindChild(ibProtocol::ibView::ibFormDesigner::FormCommands)) {
		for (const ibDataNode& cmdNode : cmdsNode->Children()) {
			ibValuePtr<ibFormCommandValue> holder(new ibFormCommandValue(this));
			if (!holder->ReadProperty(cmdNode))   // like ReadAttributes: a failed read is a failed load, not a silent drop
				return false;
			m_formCommands.emplace_back(holder);
		}
	}
	return true;
}

ibFormCommandValue* ibValueForm::PasteFormCommand(const ibDataNode& node)
{
	ibValuePtr<ibFormCommandValue> holder(new ibFormCommandValue(this));   // fresh id
	if (!holder->ReadProperty(node))
		return nullptr;
	holder->SetCommandName(MakeUniqueFormCommandName(holder->GetName()));   // keep names unique
	holder->SetCommandId(NextFormCommandId());
	m_formCommands.emplace_back(holder);
	InvalidateNames();
	return holder;
}

bool ibValueForm::RenameAttribute(ibFormAttributeValue* entry, const ibString& newName)
{
	if (entry == nullptr || newName.IsEmpty() || !IsAttributeNameUnique(newName, entry))
		return false;
	// Re-bind under the new name: drop the old local (and DataSource if main), rename, re-wire.
	DropAttributeBinds(entry);
	entry->m_attribute->SetAttributeName(newName);
	WireAttribute(entry);
	return true;
}

ibFormAttributeValue* ibValueForm::PasteAttribute(const ibDataNode& node)
{
	ibValuePtr<ibFormAttributeValue> holder(new ibFormAttributeValue(this));   // builds its description
	holder->ReadProperty(node);   // FACADE: reads the attribute AND materialises + reads the held value (a
	                              // dynamic list's Source / Settings) — not just the description, or the pasted
	                              // value is empty and the list never expands / reacts.
	auto& attr = *holder->m_attribute;   // friend access to the private description
	attr.SetMainAttribute(false);   // a paste is never the main — only one main per form
	attr.SetAttributeId(GenerateNewId());   // fresh id so its bindings never collide
	attr.SetAttributeName(MakeUniqueAttributeName(attr.GetName()));
	return AttachAttribute(std::move(holder));
}

// ⭐ A NAME IS ASKED THE WAY A MODULE MEETS IT — case-insensitively: `ThisForm.flag` and `ThisForm.Flag` are one
// member, so two attributes that differ only in case would be two the module could never tell apart.
ibFormAttributeValue* ibValueForm::GetAttribute(const ibString& name) const
{
	for (const auto& av : m_attributes)
		if (stringUtils::IsSameAs(av->GetName(), name))
			return av;
	return nullptr;
}

ibFormAttributeValue* ibValueForm::GetAttribute(unsigned int idx) const
{
	if (idx >= m_attributes.size())
		return nullptr;
	return m_attributes[idx];
}

// ⭐⭐ THE FORM'S FILLING CHECK — the seam `FillCheck` was declared against and never had.
//
// A METAOBJECT attribute is checked at the moment its object is WRITTEN
// (ibValueRecordDataObjectRef::SaveData). A form attribute has no such moment: it is form-local, it
// is never saved, and nothing in the frame ever asked. So the property serialised, offered "Don't
// check" / "Show error" in the studio, and did nothing at all (audit, 2026-08-24).
//
// ⭐ IT REPORTS AND RETURNS, it does not raise — and that is the difference from the object's road.
// A save that cannot happen must fail; a form is somebody standing in front of a window, and the
// caller decides what an unfilled field costs:
//
//     If Not ThisForm.CheckFilling() Then Return; EndIf;
//
// THE SAME WORDS as the object's road, deliberately: one sentence for one situation, so a person
// meets the same phrasing whichever side refused.
bool ibValueForm::CheckFilling() const
{
	bool filled = true;
	for (const auto& av : m_attributes) {
		if (av == nullptr || av->GetFillCheck() != ibFormAttributeFillCheck_ShowError)
			continue;
		ibValue value;
		if (av->GetValue(value) && !value.IsEmpty())
			continue;
		ibValueSystemFunction::Message(
			ibString::Format(_("""%s"" is a required field"), av->GetSynonym()),
			ibStatusMessage::ibStatusMessage_Information);
		filled = false;
	}
	return filled;
}

ibFormAttributeValue* ibValueForm::GetMainAttribute() const
{
	for (const auto& av : m_attributes)
		if (av->IsMain())
			return av;
	return nullptr;
}

// ⭐ WHAT ITS MODULE IS OFFERED (#770), asked of the form as it stands: its metaobject's own events and, over them, what
// reaches a form from the object its main attribute holds — that object's owner declares it (ibStandartProcedureKind::
// Form). Only an object is written, so a reference, a list or a number brings nothing. Collected here, on the question,
// so a main attribute the designer has just changed — or its type — is the one answered.
void ibValueForm::GetStandartProcedures(ibStandartProcedureList& list) const
{
	const ibValueMetaObjectFormBase* const creator = GetFormMetaObject();
	if (creator == nullptr)
		return;
	creator->GetStandartProcedures(list);
	const ibFormAttributeValue* const main = GetMainAttribute();
	if (main == nullptr)
		return;
	for (const ibClassId& clsid : main->GetTypeDesc().GetClsidList()) {
		if (!IsObject(clsid))
			continue;
		if (const ibValueMetaObject* const object = creator->GetMetaData()->FindAnyObjectByFilter(clsid_appMetaId(clsid)))
			object->GetStandartProcedures(list, ibStandartProcedureKind::Form);
	}
}

void ibValueForm::SetMainAttribute(ibFormAttributeValue* entry)
{
	// The source flows to whoever is main. entry == nullptr CLEARS main entirely (no attribute is
	// the data source) — the toggle-off path. SetSourceValue IncrRefs the new before the old
	// releases, so it never drops to zero mid-move; re-selecting the same main is a no-op.
	ibFormAttributeValue* oldMain = GetMainAttribute();
	// Hand the demoted main's seated source to the new main — but ONLY into an EMPTY slot. An attribute
	// that already holds its own value (a value-table with its designed columns) keeps it: promoting it
	// to main must NOT overwrite that value with the inherited source (which is empty at design time, so
	// the columns silently vanished — the reported bug). Refresh/AdjustValue below is the sole type-sync.
	if (entry != nullptr && entry != oldMain && !entry->HasHeldValue())
		entry->SetSourceValue(oldMain != nullptr ? oldMain->GetValueAsSource() : nullptr);

	// Sole-main invariant: `entry` becomes main; every other loses it. Each holder RE-MATERIALISES its
	// value from its own Type via Refresh(), whose AdjustValue KEEPS a value whose Type still matches and
	// empties a stale one — so it is the sole type-sync. A holder that owns its value (a value-table with
	// its designed columns) keeps it; only a genuinely EMPTY slot has its seated source cleared before the
	// re-materialise. Forcing SetSourceValue(nullptr) on an owned value was what silently dropped a
	// value-table's columns on set/unset-main; AdjustValue already handles the stale case without it.
	for (const auto& av : m_attributes) {
		const bool isMain = (entry != nullptr && av == entry);
		av->m_attribute->SetMainAttribute(isMain);
		if (!isMain && !av->HasHeldValue())
			av->SetSourceValue(nullptr);   // clear ONLY an empty slot; an owned value (value-table columns) survives
		av->Refresh();                     // AdjustValue keeps a type-matching value, empties a stale one
	}
	// The exported DataSource is the main's cell, and with no main there is none: left on the old one's
	// cell, the name outlived that attribute, and the next compile read freed memory (2026-12-23).
	BindExportVariable(ibT("DataSource"), entry != nullptr ? entry->GetBindValue() : nullptr);
	InvalidateNames();   // the form offers its DataSource by name, or no longer does
}

ibFormAttributeValue* ibValueForm::FindAttributeById(const ibFormId& id) const
{
	for (const auto& av : m_attributes)
		if (av->GetId() == id)
			return av;
	return nullptr;
}

bool ibValueForm::GetSourceList(ibSourceDataType kind, std::vector<ibBackendSourceHolder*>& out, const ibSourceId& id) const
{
	// tableColumn sources from its parent table, not the form's attributes.
	if (kind == ibSourceDataType::ibSourceDataType_tableColumn)
		return false;

	// A TABLE control reaches the MAIN attribute regardless of the main's own kind: an
	// OBJECT main descends into its tabular sections, a LIST main IS the table. A SCALAR
	// control must NOT see a list/table main — its "fields" are table COLUMNS that belong
	// to a tablebox, not scalar bindings (a scalar control only sees attributes whose own
	// kind is scalar). Auxiliary attributes always match by kind. The binding resolve
	// walks from the attribute (path[0] = its id, the gate) — see WalkPath.
	for (const auto& av : m_attributes) {
		if (id != ibNOT_FOUND && id != av->GetId())
			continue;
		auto& a = *av->m_attribute;   // friend access to the private description
		bool include = (a.GetSourceDataType() == kind);
		if (kind == ibSourceDataType::ibSourceDataType_table && !include) {
			// A TABLE control also reaches the MAIN (any kind) AND any COMPOSITE attribute (an object /
			// reference — NOT a scalar primitive), so the picker can DESCEND into its tabular sections.
			// Before, only the MAIN object descended; a plain object attribute on a shared form was
			// invisible to the tablebox picker (and its section-path head wouldn't resolve).
			const ibTypeDescription& td = a.GetTypeDesc();
			const bool scalar = td.ContainType(ibValueTypes::TYPE_STRING) || td.ContainType(ibValueTypes::TYPE_NUMBER)
				|| td.ContainType(ibValueTypes::TYPE_DATE) || td.ContainType(ibValueTypes::TYPE_BOOLEAN);
			include = a.IsMain() || !scalar;
		}
		if (include)
			out.push_back(av);   // the HOLDER (IS-A ibBackendSourceHolder)
		if (id != ibNOT_FOUND)
			return !out.empty();   // found, and no element has the id: one count
	}
	// …and its ELEMENTS that are sources themselves — the second kind of holder (Max, 2026-12-01). Their ids and the
	// attributes' are one count (GenerateNewId). ⭐ A TABLE BOX IS A TABLE (its kind), and a FIELD walks through it to
	// its current row: so it is offered to a field to start a path at, never to a table, and never taken whole — no
	// table is a field's value (WalkSource refuses it, the picker offers it only to open). Offered by the same kind, a
	// box had to call itself a field, and a field took a table whole (Max, 2026-12-02: «в поле ввода таблицу указать»).
	if (kind == ibSourceDataType::ibSourceDataType_attribute) {
		for (ibValueControl* control : GetControlList()) {
			if (id != ibNOT_FOUND && id != control->GetControlId())
				continue;
			// Its source view is this form, unless it is a source of its own: only such a one is probed for its holder.
			ibBackendSourceHolder* holder = nullptr;
			if (control->GetSourceView() != this && control->ConvertToValue(holder))
				out.push_back(holder);
		}
	}
	return !out.empty();
}

// ⭐ THE SOURCE A BOUND FIELD STANDS IN — the form for a field of its own; deeper, whatever the path reaches a hop short
// of the leaf, read through the door the field reads its value by. The control asked it of itself until it moved here.
ibChoiceHolder ibValueForm::GetChoiceHolderByPath(const ibSourceDescription& path)
{
	ibChoiceHolder holder(this);
	holder.m_path = path;   // where the field itself stands: its neighbours are told from it by this
	if (path.GetHopCount() == 1)
		return holder;
	ibSourceDescription above = path;
	if (above.IsOk())
		above.m_listSource.pop_back();   // every hop but the leaf
	ibValue level;
	ibSourceDataObject* standing = nullptr;
	if (!above.IsOk() || !GetValueByAttributePath(above, level) || !level.ConvertToValue(standing)) {
		holder.m_source = GetSourceObject();
		return holder;
	}
	holder.m_source = standing;
	holder.m_held = level;   // a source made on the way (an empty reference's twin) lives as long as the holder
	return holder;
}

bool ibValueForm::GetValueByAttributePath(const ibSourceDescription& desc, ibValue& result) const
{
	const std::vector<ibSourceHop>& path = desc.GetPath();
	if (path.empty())
		return false;

	// Head selects an entry from the registry → it reads the rest of the path itself.
	if (ibFormAttributeValue* attr = FindAttributeById(desc.GetFirst())) {
		const std::vector<ibSourceHop> tail(path.begin() + 1, path.end());
		return attr->GetValueByPath(tail, result);
	}

	// …or an element that is a source itself, read as the form reads any field of its own (GetValueBySourceHop): the
	// head to the form, the rest to what it hands. A head that names neither is a stale binding. NEVER feed the
	// form-local head to a record (it is not a record field → GetValueByMetaId asserts).
	return ibSourceDataObject::GetValueByPath(path, result);
}

bool ibValueForm::IsWritableBinding(const ibSourceDescription& desc) const
{
	if (IsViewOnly())
		return false;   // whole-form view-only (explicit open, or the MAIN source's modify right denied) — the
	                    // OUTER shell of the matryoshka: nothing on the form is writable.
	const std::vector<ibSourceHop>& path = desc.GetPath();
	if (path.empty())
		return false;
	if (ibFormAttributeValue* attr = FindAttributeById(desc.GetFirst())) {
		// Only an OBJECT source is written: a catalog / document OBJECT is the record this form edits, so its own
		// fields are writable. A REFERENCE is an identity, not a record — you RE-POINT it (the reference itself,
		// path [attr], stays writable), but everything read THROUGH it belongs to a foreign object and is
		// read-only. Decided from the attribute's declared TYPE, never from the value it happens to hold: an empty
		// slot is still reference-typed, and a control builds its read-only look before any value lands there. Of
		// several types, one reference is enough: a path goes past the head through that branch alone.
		// Asked before the right below, which is to change that object: a cashier who may read the customers and not
		// edit them could not pick one at the till (2026-12-27).
		if (attr->GetTypeDesc().ContainKind(ibClassKind_Reference))
			return path.size() == 1;
		// PER-SOURCE (the INNER matryoshka): a form holds MANY sources — each attribute its own. A read-only
		// role on THAT object denies its modify right, so ITS controls are read-only even when the form (its
		// main source) is writable — a writable form can still carry a read-only object. Each control asks with
		// its own binding, so this resolves per control. The right comes from the METAOBJECT, not the instance.
		if (const ibSourceDataObject* source = attr->GetSourceValue()) {
			const ibValueMetaObjectGenericData* metaObject = source->GetSourceGenericObject();
			if (metaObject != nullptr && !metaObject->AccessRight_Modify())
				return false;
		}
		if (path.size() <= 2)
			return true;     // [attr] or [attr, directField]
		// Deeper, written while the path stays in the object's OWN explorer, stepping through a FIELD of it that holds
		// tables of its own - a document's movements, Object.RegisterRecords.Stock: the set is the document's, held in
		// memory and written with it. A hop the tree does not hold is read through a reference, into another object's;
		// a section's column under a field is the current line's, not this binding's.
		const ibSourceDataObject* source = attr->GetSourceValue();
		const ibSourceExplorer* node = source != nullptr ? source->GetSourceExplorer() : nullptr;
		for (size_t idx = 1; node != nullptr && idx < path.size(); idx++) {
			node = node->FindById(path[idx].m_id);
			if (node != nullptr && idx + 1 < path.size() && !node->IsField())
				return false;
		}
		return node != nullptr;
	}
	// path[0] is always a form-local attribute (the gate) — a non-attribute head is a stale binding.
	return false;
}

bool ibValueForm::SetValueByAttributePath(const ibSourceDescription& desc, const ibValue& value)
{
	if (!IsWritableBinding(desc))
		return false;   // dot-walk binding is read-only

	const std::vector<ibSourceHop>& path = desc.GetPath();
	if (ibFormAttributeValue* attr = FindAttributeById(desc.GetFirst())) {
		const std::vector<ibSourceHop> tail(path.begin() + 1, path.end());
		return attr->SetValueByPath(tail, value);
	}

	// path[0] is always a form-local attribute (the gate) — a non-attribute head is a stale binding.
	return false;
}

//*********************************************************************************************
//*           the module's walk over them: ThisForm.Attributes / ThisForm.Commands            *
//*********************************************************************************************

#include "backend/system/value/valueMap.h"   // ibValueMap::ibValueKeyValue — an element of a walk

namespace {

// ONE WALK OVER A FORM'S LIST — over a copy of it, so an element removed while the module walks stays alive until it
// is passed. Each element comes as a Controls walk gives one: its name, and the element itself.
template <class T>
class ibFormListWalk : public ibValueIteratorState {
public:
	explicit ibFormListWalk(const std::vector<ibValuePtr<T>>& list) : m_list(list), m_it(m_list.begin()) {}
	bool MoveNext(ibValue& current) override {
		if (m_started) ++m_it; else m_started = true;
		if (m_it == m_list.end()) return false;
		T* const entry = *m_it;
		ibValue element(entry);
		current = ibValue(static_cast<ibValue*>(
			new ibValueMap::ibValueKeyValue(entry->GetName(), element)));
		return true;
	}
	void Reset() override { m_it = m_list.begin(); m_started = false; }
	bool PeekSample(ibValue& current) const override {
		current = ibValue(static_cast<ibValue*>(new ibValueMap::ibValueKeyValue()));
		return true;
	}
private:
	const std::vector<ibValuePtr<T>> m_list;
	typename std::vector<ibValuePtr<T>>::const_iterator m_it;
	bool m_started = false;
};

}

ibValueForm::ibValueFormCollectionAttribute::ibValueFormCollectionAttribute(ibValueForm* ownerForm)
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true), m_formOwner(ownerForm)
{
	m_members.Bind(this, &ibValueFormCollectionAttribute::FillMembers);
}

enum
{
	enAttributeAdd,
	enAttributeRemove,
	enAttributeFind,
	enAttributeCount
};

void ibValueForm::ibValueFormCollectionAttribute::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Add"), 2, ibT("Add(name : string, type : TypeDescription)"));
	helper.AppendProc(ibT("Remove"), 1, ibT("Remove(attribute : FormAttributeValue)"));
	helper.AppendFunc(ibT("Find"), 1, ibT("Find(name : string)"));
	helper.AppendFunc(ibT("Count"), ibT("Count()"));

	// …and each attribute by its name. The data is its id, which a removal does not shift (as for ThisForm.<name>).
	for (const auto& av : m_formOwner->m_attributes)
		helper.AppendProp(av->GetName(), true, false, av->GetId());
}

bool ibValueForm::ibValueFormCollectionAttribute::CallAsProc(const long lMethodNum, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enAttributeRemove:
		// The cast raises on anything but an attribute — except in the studio's session, where it answers null.
		if (ibFormAttributeValue* const entry = paParams[0]->ConvertToType<ibFormAttributeValue>())
			m_formOwner->RemoveAttribute(entry);
		return true;
	}
	return false;
}

bool ibValueForm::ibValueFormCollectionAttribute::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enAttributeAdd:
		if (const ibValueTypeDescription* const type = paParams[1]->ConvertToType<ibValueTypeDescription>())
			pvarRetValue = m_formOwner->AddAttribute(paParams[0]->GetString(), type->GetTypeDesc());
		return true;
	case enAttributeFind:
		if (ibFormAttributeValue* const entry = m_formOwner->GetAttribute(paParams[0]->GetString()))
			pvarRetValue = entry;
		else
			pvarRetValue = ibValue();
		return true;
	case enAttributeCount:
		pvarRetValue = m_formOwner->GetAttributeCount();
		return true;
	}
	return false;
}

bool ibValueForm::ibValueFormCollectionAttribute::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	ibFormAttributeValue* const entry = m_formOwner->FindAttributeById(m_members.GetPropData(lPropNum));
	if (entry == nullptr)
		return false;
	pvarPropVal = entry;
	return true;
}

bool ibValueForm::ibValueFormCollectionAttribute::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	// By its name too, as the form's controls are.
	const bool named = varKeyValue.GetType() == ibValueTypes::TYPE_STRING;
	ibFormAttributeValue* const entry = named ? m_formOwner->GetAttribute(varKeyValue.GetString())
		: m_formOwner->GetAttribute(varKeyValue.GetNumber().ToUInt());
	if (entry == nullptr && named)
		ibBackendRuntimeException::Error(_("Key '%s' not found!"), varKeyValue.GetString());
	if (entry == nullptr)
		return false;
	pvarValue = entry;
	return true;
}

std::shared_ptr<ibValueIteratorState> ibValueForm::ibValueFormCollectionAttribute::CreateIterator()
{
	return std::make_shared<ibFormListWalk<ibFormAttributeValue>>(m_formOwner->m_attributes);
}

ibValueForm::ibValueFormCollectionCommand::ibValueFormCollectionCommand(ibValueForm* ownerForm)
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true), m_formOwner(ownerForm)
{
	m_members.Bind(this, &ibValueFormCollectionCommand::FillMembers);
}

enum
{
	enCommandFind,
	enCommandCount
};

void ibValueForm::ibValueFormCollectionCommand::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Find"), 1, ibT("Find(name : string)"));
	helper.AppendFunc(ibT("Count"), ibT("Count()"));

	for (const auto& fc : m_formOwner->m_formCommands)
		helper.AppendProp(fc->GetName(), true, false, fc->GetId());
}

bool ibValueForm::ibValueFormCollectionCommand::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enCommandFind:
		if (ibFormCommandValue* const entry = m_formOwner->GetFormCommand(paParams[0]->GetString()))
			pvarRetValue = entry;
		else
			pvarRetValue = ibValue();
		return true;
	case enCommandCount:
		pvarRetValue = static_cast<unsigned int>(m_formOwner->m_formCommands.size());
		return true;
	}
	return false;
}

bool ibValueForm::ibValueFormCollectionCommand::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	ibFormCommandValue* const entry = m_formOwner->FindFormCommandById(m_members.GetPropData(lPropNum));
	if (entry == nullptr)
		return false;
	pvarPropVal = entry;
	return true;
}

bool ibValueForm::ibValueFormCollectionCommand::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	if (varKeyValue.GetType() == ibValueTypes::TYPE_STRING) {
		ibFormCommandValue* const entry = m_formOwner->GetFormCommand(varKeyValue.GetString());
		if (entry == nullptr)
			ibBackendRuntimeException::Error(_("Key '%s' not found!"), varKeyValue.GetString());
		pvarValue = entry;
		return true;
	}
	const unsigned int idx = varKeyValue.GetNumber().ToUInt();
	if (idx >= m_formOwner->m_formCommands.size())
		return false;
	pvarValue = static_cast<ibFormCommandValue*>(m_formOwner->m_formCommands[idx]);
	return true;
}

std::shared_ptr<ibValueIteratorState> ibValueForm::ibValueFormCollectionCommand::CreateIterator()
{
	return std::make_shared<ibFormListWalk<ibFormCommandValue>>(m_formOwner->m_formCommands);
}

//*********************************************************************************************
//*                                   construction                                          *
//*********************************************************************************************

ibFormAttributeValue::ibFormAttribute::ibFormAttribute(ibValueForm* ownerForm)
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true), m_ownerForm(ownerForm)   // true = no-register internal value
{
}

ibFormAttributeValue::ibFormAttribute::~ibFormAttribute()
{
}

const ibMetaData* ibFormAttributeValue::ibFormAttribute::GetMetaData() const
{
	// Through the form — now NON-recursive: ibValueForm::GetMetaData() resolves the creator application directly and
	// no longer delegates to the form's SOURCE object (which, for a held dynamic list, walked back here → stack
	// overflow). A dynamically-created form yields null → fall back to the ACTIVE application (always correct).
	const ibMetaData* md = m_ownerForm != nullptr ? m_ownerForm->GetMetaData() : nullptr;
	return md != nullptr ? md : ibApplicationInstance::GetActiveMetaData();
}

// Editable only when the owner form is — a form opened over a read-only metadata (a DB / file application, not the
// studio's own storage) is view-only, so its attributes must present as read-only in the inspector.
bool ibFormAttributeValue::ibFormAttribute::IsEditable() const
{
	return m_ownerForm != nullptr ? m_ownerForm->IsEditable() : true;
}

//*********************************************************************************************
//*  value entity — the wrapper holds the value; the attribute only describes its Type        *
//*********************************************************************************************

ibFormAttributeValue::ibFormAttributeValue(ibValueForm* ownerForm)
	: ibValueDynamicMembers(ibValueTypes::TYPE_VALUE), m_attribute(new ibFormAttribute(ownerForm))
{
	// The holder BUILDS and owns its description (the amorphous Name / Type / FillCheck shell): attach
	// it so those standard properties surface through the holder. The generated value is attached by
	// Refresh (when it is set, or its Type changes).
	AttachPropertyObject(m_attribute);
	m_members.Bind(this, &ibFormAttributeValue::FillMembers);
}

ibFormAttributeValue::~ibFormAttributeValue()
{
	// The source is NOT held separately — it lives in m_value (released with it). Nothing to do.
}

void ibFormAttributeValue::Refresh()
{
	// Sync the value to the CURRENT Type here (the single sync point — the converters stay pure
	// to avoid the GetMetaData recursion). A stale value (Type changed) becomes empty of the new
	// type / a fresh instance.
	m_value = m_attribute->AdjustValue(m_value);
	// Re-accumulate: the attribute (always) + the held value if it supports properties (a
	// dynamic list surfaces Source / Settings). Detach first so a Type change drops the old
	// value's properties.
	DetachAllPropertyObjects();
	AttachPropertyObject(m_attribute);
	if (ibPropertyObject* po = GetValueAsProperty())
		AttachPropertyObject(po);
	InvalidateNames();   // the members are what is attached
	ApplyAddedColumns();   // a value made anew has sections that have not had them
}

// (THE PROPERTY ASPECT LIVES IN formAttributeProperty.cpp — OnPropertyChanged, OnChildChanged and
//  the FillCheck list, the same split every control in this folder has.)

bool ibFormAttributeValue::WriteProperty(ibDataNode& node) const
{
	// The facade saves BOTH: the hidden attribute (Name / Type / FillCheck / id) and the value
	// it generates (its clsid's own data — a dynamic list's Source / Settings). The value's
	// verdict PROPAGATES: a value that refuses (a dynamic list with no source picked) makes the
	// whole attribute non-serializable — type-agnostic, the holder asks the value, not "is it a
	// dynamic list". On false the caller (WriteAttributes → WriteData) FAILS the whole form write.
	m_attribute->WriteProperty(node);
	if (ibPropertyObject* po = GetValueAsProperty())
		return po->WriteProperty(node);
	return true;
}

bool ibFormAttributeValue::ReadProperty(const ibDataNode& node)
{
	// Attribute FIRST — its Type must be known before the value materialises.
	m_attribute->ReadProperty(node);
	Refresh();   // materialises the value of the loaded Type and re-accumulates
	if (ibPropertyObject* po = GetValueAsProperty())
		po->ReadProperty(node);   // the value reads its own Source / Settings
	return true;
}

ibPropertyObject* ibFormAttributeValue::GetValueAsProperty() const
{
	ibPropertyObject* ptr = nullptr;;

	// PURE convert — NO AdjustValue here. GetSourceValue → GetValueAsSource is reached during
	// metadata resolution (form GetMetaData → GetSourceObject → GetSourceValue), and AdjustValue
	// needs that metadata → infinite recursion. The value is synced at set / Refresh time.
	m_value.ConvertToValue<ibPropertyObject>(ptr);
	return ptr;
}

ibSourceDataObject* ibFormAttributeValue::GetValueAsSource() const
{
	ibSourceDataObject* ptr = nullptr;

	// PURE convert — see GetValueAsProperty: syncing here recurses through GetMetaData.
	m_value.ConvertToValue<ibSourceDataObject>(ptr);
	return ptr;
}

void ibFormAttributeValue::SetSourceValue(ibSourceDataObject* source)
{
	// The source is NOT stored separately — it IS the held value. Seat it into the value cell
	// (the source is an ibValue, kept alive by the value's own refcount); GetValueAsSource
	// converts it back. nullptr → empty.
	ibValue* srcVal = source != nullptr ? dynamic_cast<ibValue*>(source) : nullptr;
	SetHeldValue(srcVal != nullptr ? *srcVal : ibValue());
	ApplyAddedColumns();
}

// Walk the tail through the VALUE's runtime members (FindProp / GetPropVal) — the same
// member dispatch the script uses — instead of a source-object cross-cast. Each hop id is
// resolved to a field name via metadata, then read off the live value.
bool ibFormAttributeValue::GetValueByPath(const std::vector<ibSourceHop>& tail, ibValue& result) const
{
	if (tail.empty()) { result = m_value; return true; }
	// The value IS a source object — walk the tail hops through it. One assigned by the module straight into the bound
	// slot has not been given the added columns yet: given them on the first walk into it.
	EnsureAddedColumns();
	ibSourceDataObject* src = GetValueAsSource();
	return src != nullptr && src->GetValueByPath(tail, result);
}

bool ibFormAttributeValue::SetValueByPath(const std::vector<ibSourceHop>& tail, const ibValue& value)
{
	if (tail.empty()) { m_value = value; return true; }
	// Only a DIRECT field is writable (the resolve gates deeper dot-walks read-only). The value IS a
	// source object — write it by metaId straight through the source, BYPASSING metadata (no name
	// lookup). Every source maps the id to its slot via SetValueByMetaId — a record by the attribute's
	// metaId, a constant by its own.
	ibSourceDataObject* src = GetValueAsSource();
	return src != nullptr && src->SetValueBySourceHop(tail.front(), value);
}

//*********************************************************************************************
//*                    the form as a source — over its own attributes (issue #259)            *
//*********************************************************************************************

// ⭐ MADE OF THE ATTRIBUTES AS THEY STAND, every time it is asked: the form adds, removes, renames and retypes them while
// it is open (its module too), and the explorer is their reading — a copy kept beside them would be one more thing to
// keep in step. A table-kind attribute is a table node: the rows it holds are its own to answer (ClearLinked's walk).
// Any other is a COLUMN node, and the column is the holder itself (ibBackendSourceHolder IS one): what the node
// says of it — name, synonym, type, picture — is the attribute's own answer, read by whoever lists the form's fields.
const ibSourceDataObject::ibSourceExplorer* ibValueForm::GetSourceExplorer() const
{
	m_sourceExplorer->Reset(GetControlName(), GetCaption(), 0, ibTypeDescription(GetClassType()), false, false);
	for (const ibValuePtr<ibFormAttributeValue>& attribute : m_attributes) {
		const ibFormAttributeValue* holder = attribute;
		if (holder->m_attribute->GetSourceDataType() == ibSourceDataType::ibSourceDataType_table)
			m_sourceExplorer->AppendTable(holder->GetName(), holder->GetSynonym(), holder->GetId(), holder->GetTypeDesc());
		else
			m_sourceExplorer->AppendColumn(holder, static_cast<ibSourceId>(holder->GetId()));   // a form's hop: its form-local id
	}
	// …and its elements that are sources themselves (a table box), each a column as an attribute is: the holder IS one.
	for (ibValueControl* control : GetControlList()) {
		const ibBackendSourceHolder* holder = nullptr;
		if (control->ConvertToValue(holder))
			m_sourceExplorer->AppendColumn(holder, static_cast<ibSourceId>(holder->GetId()));
	}
	return m_sourceExplorer;
}

// A hop is an attribute's id; the value is the attribute's own, read and written through its one door. An element's —
// the element itself, the source it is.
bool ibValueForm::GetValueBySourceHop(const ibSourceHop& hop, ibValue& out) const
{
	if (const ibFormAttributeValue* attribute = FindAttributeById(hop.m_id))
		return attribute->GetValueByPath({}, out);
	const ibValue element(FindControlById(hop.m_id));
	const ibBackendSourceHolder* holder = nullptr;
	if (!element.ConvertToValue(holder))
		return false;
	out = element;
	return true;
}

bool ibValueForm::SetValueBySourceHop(const ibSourceHop& hop, const ibValue& value)
{
	ibFormAttributeValue* attribute = FindAttributeById(hop.m_id);
	return attribute != nullptr && attribute->SetValueByPath({}, value);
}

ibSourceDataType ibFormAttributeValue::ibFormAttribute::GetSourceDataType() const
{
	// A table-kind Type → table; everything else (object, reference, primitive) → attribute.
	// (Column kind is parent-derived, not a form attr.) Answered by the class factory's
	// IsTableValue through the Type's CLSID — the metaobject ctor registry first, then the
	// global value registry (ibMetaData::GetAvailableCtor's own fallback). One gate covers
	// both a metatype List and a system-registered ibValueModel (the dynamic list), with no
	// dynamic_cast and no value materialisation — the same answer ibSourceDataObject::
	// IsTableSource gives a live source.
	const ibTypeDescription& typeDesc = GetTypeDesc();
	if (typeDesc.GetClsidCount() == 1) {
		const ibMetaData* metaData = GetMetaData();
		const ibClassId clsid = typeDesc.GetFirstClsid();
		const ibCtorAbstractType* typeCtor = metaData != nullptr
			? metaData->GetAvailableCtor(clsid)
			: ibValue::GetAvailableCtor(clsid);
		if (typeCtor != nullptr && typeCtor->IsTableValue())
			return ibSourceDataType::ibSourceDataType_table;
	}
	return ibSourceDataType::ibSourceDataType_attribute;
}

//*********************************************************************************************
//*                              runtime member surface                                      *
//*********************************************************************************************

#include "backend/propertyManager/propertyMembers.h"

// The member's alias is which attached object the property is of (the description first, then the value), its data
// the property's index there.
void ibFormAttributeValue::FillMembers(ibMemberTable& helper) const
{
	const std::vector<ibPropertyObject*>& attached = GetAttachedObjects();
	for (unsigned int idx = 0; idx < attached.size(); idx++)
		ibAppendPropertyMembers(helper, *attached[idx], false, idx);
}

bool ibFormAttributeValue::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	const std::vector<ibPropertyObject*>& attached = GetAttachedObjects();
	const long idx = m_members.GetPropAlias(lPropNum);
	const ibProperty* property = idx >= 0 && idx < static_cast<long>(attached.size())
		? attached[idx]->GetProperty(m_members.GetPropData(lPropNum)) : nullptr;
	return property != nullptr && property->GetDataValue(pvarPropVal);
}

//*********************************************************************************************
//*                                    serialization                                         *
//*********************************************************************************************

bool ibFormAttributeValue::ibFormAttribute::ReadProperty(const ibDataNode& node)
{
	m_attributeId = node.GetValue<ibFormId>(ibT("AttributeId"));
	m_isMain = node.GetValue<bool>(ibT("Main"));
	m_propertyName->SetNodeValue(node.GetProperty(m_propertyName->GetName()));
	m_propertyCaption->SetNodeValue(node.GetProperty(m_propertyCaption->GetName()));
	m_propertyType->SetNodeValue(node.GetProperty(m_propertyType->GetName()));
	m_propertyFillCheck->SetNodeValue(node.GetProperty(m_propertyFillCheck->GetName()));
	ReadAddedColumns(node);
	// Pure definition — no value here. The facade (ibFormAttributeValue::ReadProperty) reads
	// this attribute FIRST (Type now known), then materialises + reads the generated value.
	return ibPropertyObject::ReadProperty(node);
}

bool ibFormAttributeValue::ibFormAttribute::WriteProperty(ibDataNode& node) const
{
	node.SetValue(ibT("AttributeId"), m_attributeId);
	node.SetValue(ibT("Main"), m_isMain);
	node.SetProperty(m_propertyName->GetName(), m_propertyName->GetNodeValue());
	node.SetProperty(m_propertyCaption->GetName(), m_propertyCaption->GetNodeValue());
	node.SetProperty(m_propertyType->GetName(), m_propertyType->GetNodeValue());
	node.SetProperty(m_propertyFillCheck->GetName(), m_propertyFillCheck->GetNodeValue());
	// The columns it adds to its object's sections (#785) — a node each; none written when there are none, so a form
	// without any is stored as it was.
	if (!m_addedColumns.empty()) {
		ibDataNode& columns = node.Child(ibT("AddedColumns"));
		for (const ibValuePtr<ibFormAddedColumn>& column : m_addedColumns)
			column->WriteProperty(columns.AddChild(column->GetClassType(), column->GetFormId().GetValue()));
	}

	// The attached value (a dynamic list) writes its own data through the base entry.
	return ibPropertyObject::WriteProperty(node);
}

void ibFormAttributeValue::ibFormAttribute::ReadAddedColumns(const ibDataNode& node)
{
	m_addedColumns.clear();
	const auto columns = node.FindChild(ibT("AddedColumns"));
	if (!columns)
		return;
	for (const ibDataNode& one : columns->Children()) {
		ibValuePtr<ibFormAddedColumn> column(new ibFormAddedColumn(GetMetaData()));
		column->ReadProperty(one);
		m_addedColumns.push_back(column);
	}
}

//*********************************************************************************************
//*                    columns added to a tabular section's rows (#785)                       *
//*********************************************************************************************

ibFormAddedColumn::ibFormAddedColumn(const ibMetaData* metaData, const ibAppMetaId& section, const ibFormId& id, const ibString& name)
	: m_metaData(metaData), m_section(section), m_id(id)
{
	m_propertyName->SetValue(name);
}

ibFormAddedColumn::~ibFormAddedColumn()
{
}

bool ibFormAddedColumn::WriteProperty(ibDataNode& node) const
{
	node.SetValue<std::int64_t>(ibT("Section"), m_section.GetValue());
	node.SetValue<std::int64_t>(ibT("Id"), m_id.GetValue());
	node.SetProperty(m_propertyName->GetName(), m_propertyName->GetNodeValue());
	node.SetProperty(m_propertyCaption->GetName(), m_propertyCaption->GetNodeValue());
	node.SetProperty(m_propertyType->GetName(), m_propertyType->GetNodeValue());
	return ibPropertyObject::WriteProperty(node);
}

bool ibFormAddedColumn::ReadProperty(const ibDataNode& node)
{
	m_section = node.GetValue<std::int64_t>(ibT("Section"));
	m_id = node.GetValue<std::int64_t>(ibT("Id"));
	m_propertyName->SetNodeValue(node.GetProperty(m_propertyName->GetName()));
	m_propertyCaption->SetNodeValue(node.GetProperty(m_propertyCaption->GetName()));
	m_propertyType->SetNodeValue(node.GetProperty(m_propertyType->GetName()));
	return ibPropertyObject::ReadProperty(node);
}

namespace {

// The tabular section of that id of the object a holder holds — none when it holds no object, or one without it.
ibValueTabularSectionDataObjectBase* ibSectionOf(const ibSourceDataObject* source, const ibAppMetaId& section, ibValue& held)
{
	ibValueTabularSectionDataObjectBase* table = nullptr;
	if (source == nullptr || !source->GetValueBySourceHop(ibSourceHop{ section.GetValue() }, held) || !held.ConvertToValue(table))
		return nullptr;
	return table;
}

} // namespace

ibFormAddedColumn* ibFormAttributeValue::AddColumnToSection(const ibAppMetaId& section, const ibString& name)
{
	ibValue held;
	const ibValueTabularSectionDataObjectBase* table = ibSectionOf(GetValueAsSource(), section, held);
	ibValueForm* form = m_attribute->GetOwnerForm();
	if (table == nullptr || form == nullptr)
		return nullptr;

	// Unique among the section's columns — its attributes' and the ones added already.
	const ibValueModel::ibValueModelColumnCollection* columns = table->GetColumnCollection();
	const ibString base = name.IsEmpty() ? ibString(_("Column")) : name;
	ibString unique = base;
	for (unsigned int suffix = 0; columns != nullptr && columns->GetColumnByName(unique) != nullptr;)
		unique = ibString::Format(ibT("%s%u"), base, ++suffix);

	ibValuePtr<ibFormAddedColumn> column(new ibFormAddedColumn(GetMetaData(), section, form->GenerateNewId(), unique));
	m_attribute->m_addedColumns.push_back(column);
	ApplyAddedColumns();
	return column;
}

bool ibFormAttributeValue::RemoveAddedColumn(ibModelId columnId)
{
	std::vector<ibValuePtr<ibFormAddedColumn>>& columns = m_attribute->m_addedColumns;
	const auto found = std::find_if(columns.begin(), columns.end(),
		[columnId](const ibValuePtr<ibFormAddedColumn>& column) { return column->GetColumnId() == columnId; });
	if (found == columns.end())
		return false;
	const ibAppMetaId section = (*found)->GetSection();
	columns.erase(found);
	ApplyAddedColumns(section);
	return true;
}

ibFormAddedColumn* ibFormAttributeValue::FindAddedColumn(ibModelId columnId) const
{
	for (const ibValuePtr<ibFormAddedColumn>& column : m_attribute->m_addedColumns)
		if (column->GetColumnId() == columnId)
			return column;
	return nullptr;
}

void ibFormAttributeValue::ApplyAddedColumns(const ibAppMetaId& cleared) const
{
	const ibSourceDataObject* source = GetValueAsSource();
	if (source == nullptr)
		return;

	// Each section named once, with all its columns, in the order they were added — and the one whose last went, with none.
	std::vector<std::pair<ibAppMetaId, std::vector<ibValuePtr<ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo>>>> sections;
	auto sectionOf = [&sections](const ibAppMetaId& id) -> auto& {
		for (auto& one : sections)
			if (one.first == id)
				return one.second;
		return sections.emplace_back(id, std::vector<ibValuePtr<ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo>>()).second;
	};
	if (cleared.IsOk())
		sectionOf(cleared);
	for (const ibValuePtr<ibFormAddedColumn>& column : m_attribute->m_addedColumns)
		sectionOf(column->GetSection()).emplace_back(static_cast<ibFormAddedColumn*>(column));

	for (const auto& [id, columns] : sections) {
		ibValue held;
		if (ibValueTabularSectionDataObjectBase* table = ibSectionOf(source, id, held))
			table->SetAddedColumns(columns);
	}
}

void ibFormAttributeValue::EnsureAddedColumns() const
{
	if (m_ensuring || m_attribute->m_addedColumns.empty())
		return;
	m_ensuring = true;
	const ibSourceDataObject* source = GetValueAsSource();
	bool missing = false;
	for (const ibValuePtr<ibFormAddedColumn>& column : m_attribute->m_addedColumns) {
		ibValue held;
		const ibValueTabularSectionDataObjectBase* table = ibSectionOf(source, column->GetSection(), held);
		if (table != nullptr && table->GetAddedColumn(column->GetColumnId()) == nullptr) {
			missing = true;
			break;
		}
	}
	if (missing)
		ApplyAddedColumns();
	m_ensuring = false;
}

//*********************************************************************************************
//*                              system type registration                                    *
//*********************************************************************************************

// Registered as a system runtime value type (clsid + name come from the registry;
// GetClassName / GetClassType resolve through it — see formAttribute.h).
SYSTEM_TYPE_REGISTER(ibFormAttributeValue, "FormAttributeValue");
// The nested description is also a runtime property object (the inspector can reach it via GetClassName on a
// re-select), so it must be registered too — a SYSTEM type (no ctor; the holder creates it programmatically).
SYSTEM_TYPE_REGISTER(ibFormAttributeValue::ibFormAttributeImpl, "FormAttribute");
// …and a column one of them adds to a tabular section's rows — the inspector's after Add column (#785).
SYSTEM_TYPE_REGISTER(ibFormAddedColumn, "FormAddedColumn");
// …and the form's lists of them, as a module walks them (ThisForm.Attributes / ThisForm.Commands).
SYSTEM_TYPE_REGISTER(ibValueForm::ibValueFormCollectionAttribute, "FormAttributes");
SYSTEM_TYPE_REGISTER(ibValueForm::ibValueFormCollectionCommand, "FormCommands");
