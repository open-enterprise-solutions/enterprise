////////////////////////////////////////////////////////////////////////////
//	Description : forms — the other tree, on the same skeleton
////////////////////////////////////////////////////////////////////////////
//
// ⭐ A FORM IS NOT A DIFFERENT KIND OF THING. The metadata tree is
// ibValueMetaObject's children; the form tree is ibValueFrame's; both ride the
// same property object. So these verbs are the metadata verbs again — list what
// exists, read one, see what fits inside, add, set, remove — and anything
// learned about one tree is true of the other.
//
// WHY IT MATTERS MORE THAN IT LOOKS. Everything built without it is FACELESS: a
// catalog with no form is a table nobody sees. A developer judges a
// application by reading the tree; the person the application is FOR judges
// it by looking at a form. Until this exists, the loop ends one step before the
// only place that person lives.
//
// TWO HALVES TO A CONTROL, and the second is easy to forget: properties, and
// EVENTS. An event is stored as a property of its own and knows its own
// arguments, so it is answered here beside the rest rather than through a verb
// that would have to be remembered separately.
//
// ADDRESSED BY (form, controlId). A control's id is unique inside its form,
// which is exactly the scope a caller is working in; the form itself is a
// metaobject and keeps its NodeId like everything else.
//
////////////////////////////////////////////////////////////////////////////

#include "frmserver/mcp/mcpTool.h"
#include "frmserver/mcp/mcpClipboard.h"   // the caller's own board — not the one the keyboard uses

#include "backend/metaCollection/genericData.h"   // the owner builds the source a form binds to
#include "backend/metaCollection/partial/commonObject.h"   // ibValueMetaObjectRecordData::GetObjectForm — the form an object opens with
#include "backend/metaCollection/metaFormObject.h"
#include "backend/metaCollection/metaIntrospect.h"
#include "backend/metadataApplication.h"
#include "backend/objCtor.h"   // ibCtorMetaValueType — what a reference type points at, by its id
#include "core/description/commandDescription.h"
#include "backend/backend_exception.h"   // a path the binding refuses — said back as the refusal
#include "core/description/sourceDescription.h"
#include "backend/backend_localization.h"   // a caption is an array by language
#include "backend/propertyManager/property/propertyDataComposition.h"   // a composition, wherever it is held: the report's own
#include "backend/propertyManager/property/propertyDynamicList.h"       // …and the list's, judged by list rules
#include "core/description/compositionDescription.h"
#include "backend/tabularModel.h"   // ibValueModel — the columns of the model an attribute holds
#include "backend/system/value/valueTable.h"   // ibIsColumnsEditable — whether they are set here

#include "frmserver/visualView/ctrl/form.h"
#include "frmserver/visualView/ctrl/formAttribute.h"   // the main attribute — the head of every binding
#include "frmserver/visualView/ctrl/formAddedColumn.h" // …and the columns it adds to its object's sections (#785)
#include "frmserver/visualView/ctrl/formCommand.h"     // …and what the form can DO
#include "frmserver/visualView/layers/commandBar.h"    // ibValueCommandBar — a form's or a table's bar and its entries
#include "frmserver/visualView/visualHost.h"           // ibFormVisualDocument — the pages beside an object's form

#include <functional>   // std::function — a bar's names gathered to any depth, for a refusal (EntryNamed)
#include <set>          // the columns a form_set's entries took, each once

namespace {
using ibArg = ibMcpTool::ibMcpArgument;

// The arguments this file's tools take — declared once, and read through the same
// objects in Call, so the name a caller is told cannot drift from the name looked for.
const ibArg& ArgForm()
{
	static const ibArg s_a(ibT("form"), ibArg::Kind::Whole,
		ibMcpText("The form's NodeId."), /*required*/ true);
	return s_a;
}

// The READING verb's form argument — the same name, one more thing it may be. An edit verb keeps ArgForm: it
// stores what it changed into the form's metaobject, and a generated form has none to store into.
const ibArg& ArgFormOrObject()
{
	static const ibArg s_a(ibT("form"), ibArg::Kind::Whole,
		ibMcpText("The form's NodeId - or an OBJECT's (a document, a catalog...), for the object form it opens "
			  "with: its default one, or the one the platform GENERATES when it declares none."), /*required*/ true);
	return s_a;
}

const ibArg& ArgControl()
{
	static const ibArg s_a(ibT("control"), ibArg::Kind::Whole,
		ibMcpText("The control's id, from form_get. Omit for the form itself."));
	return s_a;
}

const ibArg& ArgClass()
{
	static const ibArg s_a(ibT("class"), ibArg::Kind::Text,
		ibMcpText("The control's class: Field, Table, Button, Static, Layout..."), /*required*/ true);
	return s_a;
}

const ibArg& ArgParent()
{
	static const ibArg s_a(ibT("parent"), ibArg::Kind::Whole,
		ibMcpText("The control it goes inside, from form_get. Omit for the form itself."));
	return s_a;
}

// The ADDING verb's class — the same name, one thing fewer it must be: form_add makes an attribute or a form command
// instead when one of those is named, and a class is then not asked for.
const ibArg& ArgClassToAdd()
{
	static const ibArg s_a(ibT("class"), ibArg::Kind::Text,
		ibMcpText("The control's class: Field, Table, TableColumn, ColumnLayout, Pages, "
			  "Page, Spreadsheet, Button, Layout... Not needed when `attribute` or `command` is given. CommandBarItem puts "
			  "a command on a COMMAND BAR instead: `parent` the table whose bar (omitted, the form's), `path` the command "
			  "as form_bind names a button's; CommandBarSubmenu a submenu there, to hold commands and submenus. BEFORE A "
			  "Button: what the whole form does - create, load, calculate, refresh - goes on the form's bar, several of a "
			  "kind in one submenu, and what one table does on that table's; a Button is for what belongs beside the field "
			  "or the figure it stands by, and for a form whose content the buttons are (a till, an assistant's Next)."));
	return s_a;
}

// ⭐ WHERE ON A BAR — the submenu an entry goes inside, by the name form_get shows it under (an entry with a `submenu`):
// the bar's names are one set, so a name finds it at any depth.
const ibArg& ArgSubmenu()
{
	static const ibArg s_a(ibT("submenu"), ibArg::Kind::Text,
		ibMcpText("For a CommandBarItem or a CommandBarSubmenu: the submenu of that bar it goes inside, by its name - "
			  "form_get shows one as an entry with a `submenu`, under its `name`. Omit for the bar itself."));
	return s_a;
}

// ⭐ THE OTHER TWO TREES OF A FORM, addressed by NAME beside a control's id: an ATTRIBUTE — what the form holds —
// and a form COMMAND — what it can do. The studio edits all three the same way, so the verbs are the same verbs.
const ibArg& ArgAttribute()
{
	static const ibArg s_a(ibT("attribute"), ibArg::Kind::Text,
		ibMcpText("A form ATTRIBUTE, by name - form_get lists them. Given instead of `control`, the verb acts on the "
			  "attribute: its Name, Caption, Type, FillCheck, and what its value carries - a dynamic list's or a "
			  "data composition's `Settings` is the whole composition, in the shape report_get answers; a value "
			  "table's or tree's `Columns` its columns."));
	return s_a;
}

const ibArg& ArgCommand()
{
	static const ibArg s_a(ibT("command"), ibArg::Kind::Text,
		ibMcpText("A form COMMAND, by name - form_get lists them. Given instead of `control`, the verb acts on the "
			  "command: its Name, Caption, Picture, and its event `Action` - the procedure in the form's module it runs."));
	return s_a;
}

const ibArg& ArgType()
{
	static const ibArg s_a(ibT("type"), ibArg::Kind::Text,
		ibMcpText("The attribute's type in words, as metadata_set_type takes one: DynamicList, DataComposition, "
			  "ValueTable, ValueTree, String, Number, Date, Boolean, CatalogRef.Goods, DocumentObject.Sale. Omitted: String."));
	return s_a;
}

const ibArg& ArgName()
{
	static const ibArg s_a(ibT("name"), ibArg::Kind::Text,
		ibMcpText("What to call it. This is the name a module refers to it by."));
	return s_a;
}

const ibArg& ArgProperty()
{
	static const ibArg s_a(ibT("property"), ibArg::Kind::Text,
		ibMcpText("Which property - or which EVENT, they are named in one space and form_control "
			  "lists them together."), /*required*/ true);
	return s_a;
}

// The BINDING verb's property — the same name, one thing fewer it must be: what a control is bound by is its Source
// or the command of a Button (Command): a control has one of the two.
const ibArg& ArgPropertyToBind()
{
	static const ibArg s_a(ibT("property"), ibArg::Kind::Text,
		ibMcpText("Which binding property. Omitted: the control's own - Source, what a field or a table shows. A Button's is Command, and "
			  "`path` names the command as the studio's picker offers it: a standard action 'Form.Close', a table's "
			  "'Form.<table>.Add', a form command or an application's command by its name."));
	return s_a;
}

const ibArg& ArgValue()
{
	// Kind::Any, like metadata_set's `value` — ibMcpSetProperty reads the scalar AND the composite, and a
	// composite property (a picture) is sent back in the shape form_control read it in. Declared as text
	// it was refused at the gate before the property could judge it.
	static const ibArg s_a(ibT("value"), ibArg::Kind::Any,
		ibMcpText("The value, IN ITS OWN TYPE. For a closed set, the word. For an event, the NAME of the "
			  "procedure in the form's module that handles it - the answer says which arguments it "
			  "receives. For a composite one - a picture - the same shape form_control shows it in."));
	return s_a;
}

const ibArg& ArgPath()
{
	static const ibArg s_a(ibT("path"), ibArg::Kind::Text,
		ibMcpText("Unfold this far in, as a dotted path of field names: 'Products' for a "
			  "tabular section's columns, 'Warehouse' to step through a reference into "
			  "what it points at, 'Products.Product.Supplier' on through every reference after it - "
			  "as deep as it is written. Omit for the top level. It starts at the form's MAIN attribute; opened "
			  "with another attribute's name ('Prices.Price', 'Report') it starts at that one instead."));
	return s_a;
}

// ⭐ A COMMAND BAR — the form's own or a table's — and the entries the author put on it: the bar addressed by the id of
// the control it belongs to, an entry by NAME, as the attributes and the commands are: the bar's names are one namespace
// (ibValueCommandBar::HasItemName), so a name finds one entry wherever it stands.
const ibArg& ArgBar()
{
	static const ibArg s_a(ibT("bar"), ibArg::Kind::Whole,
		ibMcpText("A COMMAND BAR: the id of the control whose bar it is, from form_get (a control with one shows its "
			  "`commandBar`), or 0 for the form's own. Given instead of `control`, the verb acts on that bar - on "
			  "its `entry` when one is named, else on the bar itself: its AutoFill, AutoFillLocation and ShowSearch."));
	return s_a;
}

const ibArg& ArgEntry()
{
	static const ibArg s_a(ibT("entry"), ibArg::Kind::Text,
		ibMcpText("A command or a submenu the author put on that `bar`, by its name - one name on the whole bar, at any "
			  "depth. form_control with `bar` lists them."));
	return s_a;
}

const ibArg& ArgSlot()
{
	static const ibArg s_a(ibT("slot"), ibArg::Kind::Text,
		ibMcpText("Which buffer to put it in. Omit for the usual one."));
	return s_a;
}

// THE FORM AS A TREE, built the way the editor builds it — there is one road in
// (ibValueForm + LoadFormData) and this is it. Returned HELD (an ibValuePtr) for
// the length of one question — the caller's holder gives the reference back on
// any way out: nothing here edits a form somebody has open, and nothing here
// leaves one behind.
ibValuePtr<ibValueForm> OpenForm(const ibDataNode& params, ibString& refusal,
	bool* generated = nullptr, ibValueMetaObjectFormBase** creatorOut = nullptr)
{
	ibMetaData* const metaData = ibMcpMetaDataNamed(params, refusal);
	if (metaData == nullptr)
		return nullptr;

	const ibAppMetaId id(ArgForm().Whole(params));
	if (!id.IsOk()) {
		refusal = ibMcpText("Pass the form's NodeId - metadata_get on the owning object lists its forms.");
		return nullptr;
	}

	ibValueMetaObject* object = ibFindMetaObjectById(metaData, id);
	if (object == nullptr) {
		refusal = ibString::Format(ibMcpText("Nothing in this application has id %lld."), static_cast<long long>(id));
		return nullptr;
	}

	ibValueMetaObjectFormBase* creator =
		object->ConvertToType<ibValueMetaObjectFormBase>();
	if (creator == nullptr) {
		refusal = ibString::Format(ibMcpText("'%s' is not a form."), object->GetName());
		return nullptr;
	}

	// Handed back so a caller that CHANGES the form can store it again: the value
	// form is a working copy, the metaobject is where the layout lives.
	if (creatorOut != nullptr)
		*creatorOut = creator;

	if (generated != nullptr)
		*generated = creator->IsEmptyForm();

	// ⭐⭐ THROUGH THE OWNER, BECAUSE THE OWNER IS WHAT BINDS THE SOURCE.
	//
	// There are two kinds of form and they enter differently: a form declared
	// under an object goes through that object, which builds the SOURCE its kind
	// implies — a list form gets the list, an object form a new object — and a
	// SHARED form, standing under Shared, builds standalone. Both land on
	// CreateAndBuildForm underneath; the difference is entirely the source.
	//
	// The first version called CreateAndBuildForm directly and passed nullptr for
	// the source. The form came back with nothing in it, because a generated
	// layout is generated FROM the source: no source, no fields. The mistake was
	// not the missing argument — it was reaching past the owner for a thing only
	// the owner knows how to make.
	ibFormPtr<ibBackendValueForm> built;

	if (const ibValueMetaObjectGenericData* owner =
			object->GetParent() != nullptr
				? object->GetParent()->ConvertToType<ibValueMetaObjectGenericData>()
				: nullptr) {

		built = owner->CreateObjectForm(creator);
	}
	else {
		built = ibValueMetaObjectFormBase::CreateAndBuildForm(
			ibFormRequest(), creator, creator->GetTypeForm(), nullptr, nullptr);
	}

	const ibValuePtr<ibValueForm> form(built);
	if (!form) {
		refusal = ibString::Format(
			ibMcpText("'%s' could not be opened. Its module may have refused - if it raised, journal_read "
			  "with `level: error` has the failure, with its module and line."), object->GetName());
		return nullptr;
	}

	return form;
}

// …OR THE FORM AN OBJECT OPENS WITH, when the id is the object's own: its default object form, or the one the
// platform GENERATES when it declares none — built by the object itself (GetObjectForm), the very call the running
// application opens it with. An application built from command groups and commands needs no form of its own for
// its commands to stand on the bar, so the form worth reading is often one nobody created.
//
// Answers nullptr with NO refusal when the id is not such an object — OpenForm then answers for it.
ibValuePtr<ibValueForm> OpenObjectForm(const ibDataNode& params, ibString& refusal, bool& generated)
{
	ibString unopened;   // OpenForm says it, when this hands the id on
	ibMetaData* const metaData = ibMcpMetaDataNamed(params, unopened);
	if (metaData == nullptr)
		return nullptr;

	const ibAppMetaId id(ArgFormOrObject().Whole(params));
	ibValueMetaObject* object = id.IsOk() ? ibFindMetaObjectById(metaData, id) : nullptr;
	const ibValueMetaObjectRecordData* record =
		object != nullptr ? object->ConvertToType<ibValueMetaObjectRecordData>() : nullptr;
	if (record == nullptr)
		return nullptr;

	const ibValuePtr<ibValueForm> form(record->GetObjectForm());
	if (!form) {
		refusal = ibString::Format(
			ibMcpText("The object form of '%s' could not be opened. Its module may have refused - if it raised, "
			  "journal_read with `level: error` has the failure, with its module and line."), object->GetName());
		return nullptr;
	}

	const ibValueMetaObjectFormBase* creator = form->GetFormMetaObject();
	generated = creator == nullptr || creator->IsEmptyForm();
	return form;
}

// ⭐ THE ONE PLACE THAT SAYS A CONTROL — the twin of ibMcpSayObject for the other tree with
// properties on it. The tree walk said it one way and the three verbs that answer about a single
// control each said it their own: `controlId` here and nowhere else, `class` without `kind`, a
// name emitted even when it is only the class name repeated. A caller then holds one vocabulary
// per verb instead of one per server.
//
// Asked of the control's own methods, so nothing here knows how a form is stored.
void SayControl(ibValueFrame* control, ibDataNode& node)
{
	if (control == nullptr)
		return;

	node.AddField(ibT("controlId"), ibDataValue::Int(control->GetControlId()));
	node.SetValue(ibT("class"), control->GetClassName());

	// Only when it says something the class has not. An unnamed control answers with its class,
	// and repeating it reads as a name somebody chose.
	const ibString name = control->GetControlName();
	if (!name.IsEmpty() && name != control->GetClassName())
		node.SetValue(ibT("name"), name);

	// The FAMILY, beside the class: a sizer, a control, a container. It decides
	// what may go inside, and a caller reading only class names cannot tell a
	// container from a leaf.
	node.SetValue(ibT("kind"), control->GetObjectTypeName());
}

// ⭐ AND THE EVENTS of any part — a control's, a form command's Action. Each carries the ARGUMENTS its handler is
// called with: the half that decides what a handler can be written to do, and the half that cannot be guessed from
// the event's name.
void SayEvents(const ibPropertyObject* part, ibDataNode& node)
{
	std::vector<ibDataValue> events;
	for (unsigned int index = 0; index < part->GetEventCount(); ++index) {

		ibEvent* event = part->GetEvent(index);
		if (event == nullptr)
			continue;

		std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
		entry->SetValue(ibT("name"), event->GetName());

		const ibString handler = event->GetValue().GetString();
		if (!handler.IsEmpty())
			entry->SetValue(ibT("handler"), handler);

		std::vector<ibDataValue> args;
		for (const ibString& arg : event->GetArgs())
			args.push_back(ibDataValue::String(arg));

		if (!args.empty())
			entry->AddField(ibT("arguments"), ibDataValue::Array(args));

		events.push_back(ibDataValue::Child(entry));
	}

	node.AddField(ibT("events"), ibDataValue::Array(events));
}

// ⭐ A COMMAND BAR AS IT WILL STAND — built by the bar itself (BuildCommands, the very call the toolbar is filled from),
// so what is read here is what a person will see: the standard actions, the object's own commands, the author's
// commands, and a GROUP — the author's submenu, a command group of the form command bar — as ONE entry carrying its
// submenu: its entries the same way, to any depth. An entry the author put there says its `name`, the one a module and
// the verbs' `entry` reach it by.
std::vector<ibDataValue> BarEntries(const std::vector<ibCommandEntry>& commands)
{
	std::vector<ibDataValue> entries;
	for (const ibCommandEntry& entry : commands) {
		// A separator; and a command of the author's with nothing to run, which no person sees where the form runs.
		if (entry.id == ibNOT_FOUND || entry.IsUnbound())
			continue;

		std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
		if (entry.item != nullptr)
			node->SetValue(ibT("name"), entry.item->GetName());
		node->SetValue(ibT("caption"), entry.caption);
		node->SetValue(ibT("kind"), ibString(entry.kind == ibCommandEntryKind_Group ? ibT("group")
			: entry.kind == ibCommandEntryKind_QuickFilter ? ibT("quickFilter") : ibT("command")));
		if (!entry.enabled)
			node->AddField(ibT("enabled"), ibDataValue::Bool(false));

		if (entry.kind == ibCommandEntryKind_Group) {
			node->AddField(ibT("picture"), ibDataValue::Bool(!entry.picture.IsEmptyPicture()));
			if (!entry.tooltip.IsEmpty())
				node->SetValue(ibT("tooltip"), entry.tooltip);
			node->AddField(ibT("submenu"), ibDataValue::Array(BarEntries(entry.members)));
		}

		entries.push_back(ibDataValue::Child(node));
	}
	return entries;
}

// One control, and everything under it. Recursive because the tree is, and
// because a caller asking about a form wants its shape, not its first row.
ibDataValue ControlEntry(ibValueFrame* control)
{
	std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();

	SayControl(control, *node);

	// …and the command bar it shows of its own, a table's, as the form's is said (BarEntries): its id is a `bar`. A table
	// bound to the form's main attribute shows none — the form's serves it.
	if (control->HasCommandBar())
		node->AddField(ibT("commandBar"), ibDataValue::Array(BarEntries(control->GetCommandBar()->BuildCommands())));

	std::vector<ibDataValue> children;
	for (unsigned int index = 0; index < control->GetChildCount(); ++index) {
		if (ibValueFrame* child = control->GetChild(index))
			children.push_back(ControlEntry(child));
	}

	if (!children.empty())
		node->AddField(ibT("children"), ibDataValue::Array(children));

	return ibDataValue::Child(node);
}

// The attribute a caller NAMED — refused with the names there are, the shape every refusal here takes, so a wrong
// name costs one call rather than a round trip through form_get.
ibFormAttributeValue* AttributeNamed(const ibValueForm* form, const ibString& name, ibString& refusal)
{
	if (ibFormAttributeValue* entry = form->GetAttribute(name))
		return entry;

	ibString known;
	for (unsigned int index = 0; index < form->GetAttributeCount(); ++index) {
		if (const ibFormAttributeValue* one = form->GetAttribute(index))
			known << (known.IsEmpty() ? ibT("") : ibT(", ")) << one->GetName();
	}

	refusal = known.IsEmpty()
		? ibMcpText("This form has no attributes at all.")
		: ibString::Format(ibMcpText("This form has no attribute called '%s'. It has: %s."), name, known);
	return nullptr;
}

// …and the form command, the same way.
ibFormCommandValue* CommandNamed(const ibValueForm* form, const ibString& name, ibString& refusal)
{
	if (ibFormCommandValue* command = form->GetFormCommand(name))
		return command;

	ibString known;
	for (const ibValuePtr<ibFormCommandValue>& entry : form->GetFormCommands()) {
		if (entry)
			known << (known.IsEmpty() ? ibT("") : ibT(", ")) << entry->GetName();
	}

	refusal = ibString::Format(ibMcpText("This form has no command '%s'. It has: %s."),
		name, known.IsEmpty() ? ibString(ibT("none")) : known);
	return nullptr;
}

// What an entry of a bar answers as its class — CommandBarItem, CommandBarSubmenu: asked of it as the value it is (the
// property object answers the same name, and a layer object is both).
ibString BarEntryClass(const ibValueLayerObject* entry)
{
	const ibValue* const value = entry;
	return value->GetClassName();
}

// ⭐ THE BAR A CALLER NAMED, by the id of the control it belongs to — 0, or the form's own id, the form's. Refused with
// what is wrong: no such control, or one that shows no bar of its own (a table bound to the form's main attribute is
// served by the form's).
ibValueCommandBar* BarNamed(ibValueForm* form, std::int64_t id, ibString& refusal)
{
	ibValueFrame* const owner = id == 0 || id == (std::int64_t)form->GetControlId()
		? static_cast<ibValueFrame*>(form) : form->FindControlById((ibFormId)id);
	if (owner == nullptr) {
		refusal = ibString::Format(ibMcpText("This form has no control with id %i. form_get lists them."), (int)id);
		return nullptr;
	}
	if (!owner->HasCommandBar()) {
		refusal = ibString::Format(ibMcpText("'%s' shows no command bar of its own - form_get shows the `commandBar` "
			"of a control that does; a table bound to the form's main attribute is served by the form's: `bar` 0."),
			owner->GetControlName());
		return nullptr;
	}
	return owner->GetCommandBar();
}

// The entry of `bar` a caller NAMED — a command or a submenu, at any depth: a member of the bar under its name, as the
// form's module reaches it (`CommandBar.<Name>`), so the two find the same one, case not counting. Refused with the
// names the bar has.
ibValueLayerObject* EntryNamed(ibValueCommandBar* bar, const ibString& name, ibString& refusal)
{
	ibValue member;
	ibValueLayerObject* found = nullptr;
	const long index = bar->FindProp(name);
	if (index != ibNOT_FOUND && bar->GetPropVal(index, member) && member.ConvertToValue(found))
		return found;

	ibString known;
	const std::function<void(const ibValueLayerObject*)> gather = [&gather, &known](const ibValueLayerObject* holder) {
		for (unsigned int idx = 0; idx < holder->GetChildCount(); idx++) {
			const ibValueLayerObject* const child = holder->GetChild(idx);
			known << (known.IsEmpty() ? ibT("") : ibT(", ")) << child->GetName();
			if (child->IsLayerContainer())
				gather(child);
		}
	};
	gather(bar);

	refusal = known.IsEmpty()
		? ibString::Format(ibMcpText("This command bar has no entry '%s' - nothing was put on it yet."), name)
		: ibString::Format(ibMcpText("This command bar has no entry '%s'. It has: %s."), name, known);
	return nullptr;
}

// …and the one an entry goes INTO: a submenu of `bar` by name — a command holds nothing.
ibValueLayerObject* SubmenuNamed(ibValueCommandBar* bar, const ibString& name, ibString& refusal)
{
	ibValueLayerObject* const found = EntryNamed(bar, name, refusal);
	if (found != nullptr && !found->IsLayerContainer()) {
		refusal = ibString::Format(ibMcpText("'%s' is a command, not a submenu - only a submenu holds entries."), name);
		return nullptr;
	}
	return found;
}

// ⭐ AN ENTRY TAKEN OFF ITS BAR, with all it holds — asked for (form_remove), or because the call that put it on is refused:
// refused whole, as an attribute of another type is (AddAttribute). Left in the form, the next change that stores it
// stored it too (2026-12-15: a submenu refused its name, and `Submenu1` stood on the bar).
void TakeOffBarEntry(ibValueLayerObject* entry)
{
	const ibValueCommandBar* const bar = entry->GetBar();
	entry->GetParent()->RemoveChild(entry);
	if (bar != nullptr)
		bar->InvalidateNames();
}

// ⭐ THE BAR'S TREE AS THE STUDIO'S TREE SHOWS IT — each entry the author put there by its name and class, a submenu's
// entries under it, to any depth; hidden ones and ones bound to nothing among them. What form_get's `commandBar` leaves
// out, because a person never sees it, is still the author's to address.
ibDataValue SayBarEntries(const ibValueLayerObject* holder)
{
	std::vector<ibDataValue> entries;
	for (unsigned int idx = 0; idx < holder->GetChildCount(); idx++) {
		const ibValueLayerObject* const child = holder->GetChild(idx);
		auto node = std::make_shared<ibDataNode>();
		node->SetValue(ibT("name"), child->GetName());
		node->SetValue(ibT("class"), BarEntryClass(child));
		if (child->IsLayerContainer())
			node->AddField(ibT("entries"), SayBarEntries(child));
		entries.push_back(ibDataValue::Child(node));
	}
	return ibDataValue::Array(entries);
}

// ⭐ THE COLUMNS OF THE MODEL AN ATTRIBUTE HOLDS, as ONE property of the attribute: `Columns`. Asked of the model — every
// model has its columns (ibValueModel::GetColumnCollection) — not of what it is: a value table's or tree's live in the
// value and are stored with it, each the property object the studio's inspector names and types after Add column
// (ibFormDesignView::FindColumnById); a value list's or a dynamic list's are what the list is, said and not set. No
// property of the attribute holds them, so these say them beside its properties and set them whole.
using ibValueModelColumnInfo = ibValueModel::ibValueModelColumnCollection::ibValueModelColumnInfo;

// The columns of the model the attribute holds — none for an object or a value of one kind.
ibValueModel::ibValueModelColumnCollection* ColumnsHeld(ibFormAttributeValue* attribute)
{
	ibValueModel* model = nullptr;
	return attribute->GetBindValue()->ConvertToValue(model) ? model->GetColumnCollection() : nullptr;
}

// The column as the property object it is, where it is one: a value table's or tree's is; a list's is not.
ibPropertyObject* ColumnProperties(ibValueModelColumnInfo* column)
{
	ibPropertyObject* properties = nullptr;
	return column != nullptr && column->ConvertToValue(properties) ? properties : nullptr;
}

// Each column its `id` — what a control bound to it names — and its properties by name, each value as the walk says it
// (a caption by language, a type as metadata_set_type takes one): the shape SetColumns takes back. A column that is no
// property object says its Name.
ibDataValue SayColumns(const ibValueModel::ibValueModelColumnCollection* cols)
{
	std::vector<ibDataValue> columns;
	for (unsigned int index = 0; index < cols->GetColumnCount(); ++index) {
		ibValueModelColumnInfo* const column = cols->GetColumnInfo(index);
		if (column == nullptr)
			continue;
		auto entry = std::make_shared<ibDataNode>();
		entry->AddField(ibT("id"), ibDataValue::Int(column->GetColumnId()));
		if (const ibPropertyObject* const properties = ColumnProperties(column)) {
			ibDataNode walked;
			ibMcpSayProperties(properties, walked);
			if (const std::optional<ibDataValue> said = walked.FindField(ibT("properties"))) {
				for (const ibDataValue& one : said->AsArray()) {
					const std::optional<ibDataNode> property = one.AsChild();
					const std::optional<ibDataValue> value = property ? property->FindField(ibT("value")) : std::nullopt;
					if (value)
						entry->AddField(property->GetValue<ibString>(ibT("name")), *value);
				}
			}
		}
		else {
			entry->SetValue(ibT("Name"), column->GetColumnName());
		}
		columns.push_back(ibDataValue::Child(entry));
	}
	return ibDataValue::Array(std::move(columns));
}

// ⭐ THE COLUMNS AN ATTRIBUTE ADDS TO THE ROWS OF ITS OBJECT'S TABULAR SECTIONS (#785), as one property of it:
// `AddedColumns`. Kept with the attribute (ibFormAttributeValue::GetAddedColumns), each the property object the studio's
// inspector edits after the section's Add column; a section named by its name, as the object's explorer names it.

// The tabular sections of the object the attribute holds — its explorer's, by name. None when it holds no object.
const ibSourceExplorer* SectionsHeld(const ibFormAttributeValue* attribute)
{
	const ibSourceDataObject* const source = attribute->GetSourceValue();
	return source != nullptr && !source->IsTableSource() ? source->GetSourceExplorer() : nullptr;
}

const ibSourceExplorer* SectionNamed(const ibSourceExplorer* sections, const ibString& name)
{
	for (unsigned int index = 0; sections != nullptr && index < sections->GetHelperCount(); ++index) {
		const ibSourceExplorer* const one = sections->GetHelper(index);
		if (one != nullptr && one->IsTableSection() && one->GetSourceName().IsSameAs(name, false))
			return one;
	}
	return nullptr;
}

ibString SectionName(const ibSourceExplorer* sections, const ibAppMetaId& id)
{
	for (unsigned int index = 0; sections != nullptr && index < sections->GetHelperCount(); ++index) {
		const ibSourceExplorer* const one = sections->GetHelper(index);
		if (one != nullptr && one->IsTableSection() && one->GetSourceId() == id.GetValue())
			return one->GetSourceName();
	}
	return ibString();
}

ibDataValue SayAddedColumns(const ibFormAttributeValue* attribute)
{
	const ibSourceExplorer* const sections = SectionsHeld(attribute);
	std::vector<ibDataValue> columns;
	for (const ibValuePtr<ibFormAddedColumn>& column : attribute->GetAddedColumns()) {
		auto entry = std::make_shared<ibDataNode>();
		entry->AddField(ibT("id"), ibDataValue::Int(column->GetColumnId()));
		entry->SetValue(ibT("Section"), SectionName(sections, column->GetSection()));
		ibDataNode walked;
		ibMcpSayProperties(column, walked);
		if (const std::optional<ibDataValue> said = walked.FindField(ibT("properties"))) {
			for (const ibDataValue& one : said->AsArray()) {
				const std::optional<ibDataNode> property = one.AsChild();
				const std::optional<ibDataValue> value = property ? property->FindField(ibT("value")) : std::nullopt;
				if (value)
					entry->AddField(property->GetValue<ibString>(ibT("name")), *value);
			}
		}
		columns.push_back(ibDataValue::Child(entry));
	}
	return ibDataValue::Array(std::move(columns));
}

// …and set whole, as Columns are: an entry by its `id` first, then by its Section and Name among the ones no id took;
// none, a new one of that Section (a String unless its Type says otherwise). One no entry names goes, its cells with it.
// A Name a column of the section has already — an attribute of it — is refused: a row reads both by name.
bool SetAddedColumns(ibFormAttributeValue* attribute, const ibDataNode& params, ibDataNode& result, ibString& refusal)
{
	const ibSourceExplorer* const sections = SectionsHeld(attribute);
	if (sections == nullptr) {
		refusal = ibString::Format(ibMcpText("'%s' holds no object - AddedColumns are the columns an object attribute "
			"adds to the rows of its tabular sections."), attribute->GetName());
		return false;
	}
	const std::optional<ibDataValue> given = params.FindField(ArgValue().Name());
	if (!given || given->Kind() != ibDataKind::Array) {
		refusal = ibMcpText("AddedColumns take a list - one {Section, Name, Caption, Type} per column, with the `id` "
			"form_control gave on one there is already; an empty list leaves none.");
		return false;
	}

	struct ibWanted { ibDataNode m_entry; ibString m_name; ibAppMetaId m_section; ibFormAddedColumn* m_column = nullptr; };
	std::vector<ibWanted> wanted;
	std::set<const ibFormAddedColumn*> kept;
	for (const ibDataValue& item : given->AsArray()) {
		const std::optional<ibDataNode> entry = item.AsChild();
		if (!entry) {
			refusal = ibMcpText("Each added column is an object - {Section, Name, Caption, Type}, with `id` on one there "
				"is already.");
			return false;
		}
		ibWanted one{ *entry, entry->GetValue<ibString>(ibT("Name")) };
		if (entry->Has(ibT("id"))) {
			const std::int64_t id = entry->GetValue<std::int64_t>(ibT("id"));
			one.m_column = attribute->FindAddedColumn(id);
			if (one.m_column == nullptr) {
				refusal = ibString::Format(ibMcpText("'%s' adds no column with id %lld - form_control lists them."),
					attribute->GetName(), static_cast<long long>(id));
				return false;
			}
			if (!kept.insert(one.m_column).second) {
				refusal = ibString::Format(ibMcpText("The column with id %lld is given twice."), static_cast<long long>(id));
				return false;
			}
			one.m_section = one.m_column->GetSection();
			if (one.m_name.IsEmpty())
				one.m_name = one.m_column->GetColumnName();
		}
		else {
			const ibString sectionName = entry->GetValue<ibString>(ibT("Section"));
			const ibSourceExplorer* const section = SectionNamed(sections, sectionName);
			if (section == nullptr) {
				refusal = ibString::Format(ibMcpText("'%s' has no tabular section '%s' - form_source lists them."),
					attribute->GetName(), sectionName);
				return false;
			}
			one.m_section = section->GetSourceId();
			if (one.m_name.IsEmpty()) {
				refusal = ibMcpText("An added column needs its Name - or the `id` of one there is already.");
				return false;
			}
		}
		wanted.push_back(std::move(one));
	}
	for (ibWanted& one : wanted) {
		if (one.m_column != nullptr)
			continue;
		for (const ibValuePtr<ibFormAddedColumn>& column : attribute->GetAddedColumns()) {
			ibFormAddedColumn* const that = column;
			if (!kept.contains(that) && that->GetSection() == one.m_section && that->GetColumnName().IsSameAs(one.m_name, false)) {
				one.m_column = that;
				kept.insert(that);
				break;
			}
		}
	}
	for (std::size_t i = 0; i < wanted.size(); ++i) {
		// …a name the section's own columns have is refused; two of one section with one name too.
		if (const ibSourceExplorer* const section = SectionNamed(sections, SectionName(sections, wanted[i].m_section))) {
			for (unsigned int index = 0; index < section->GetHelperCount(); ++index) {
				const ibSourceExplorer* const own = section->GetHelper(index);
				if (own != nullptr && own->GetSourceId() >= 0 && own->GetSourceName().IsSameAs(wanted[i].m_name, false)) {
					refusal = ibString::Format(ibMcpText("The section '%s' has a column '%s' of its own."),
						section->GetSourceName(), wanted[i].m_name);
					return false;
				}
			}
		}
		for (std::size_t j = i + 1; j < wanted.size(); ++j) {
			if (wanted[i].m_section == wanted[j].m_section && wanted[i].m_name.IsSameAs(wanted[j].m_name, false)) {
				refusal = ibString::Format(ibMcpText("Two added columns of one section are called '%s'."), wanted[i].m_name);
				return false;
			}
		}
	}

	// The ones that go are counted now and taken last, so a new one never meets a name one of them still has.
	std::vector<ibModelId> gone;
	std::vector<ibDataValue> removed;
	for (const ibValuePtr<ibFormAddedColumn>& column : attribute->GetAddedColumns()) {
		const ibFormAddedColumn* const that = column;
		if (!kept.contains(that)) {
			gone.push_back(that->GetColumnId());
			removed.push_back(ibDataValue::String(that->GetColumnName()));
		}
	}
	for (const ibModelId id : gone)
		attribute->RemoveAddedColumn(id);

	for (ibWanted& one : wanted) {
		if (one.m_column == nullptr) {
			one.m_column = attribute->AddColumnToSection(one.m_section, one.m_name);
			if (one.m_column == nullptr) {
				refusal = ibString::Format(ibMcpText("'%s' did not take the column '%s'."), attribute->GetName(), one.m_name);
				return false;
			}
		}
		for (const auto& [field, value] : one.m_entry.Fields()) {
			if (field == ibT("id") || field == ibT("Section"))
				continue;
			ibProperty* const property = one.m_column->GetProperty(field);
			if (property == nullptr) {
				refusal = ibString::Format(ibMcpText("An added column has no '%s' - form_control says what one has."), field);
				return false;
			}
			ibDataNode said;
			said.AddField(ibMcpValueArgument().Name(), value);
			ibDataNode answer;
			if (!ibMcpSetProperty(property, said, answer, refusal)) {
				refusal = ibString::Format(ibMcpText("The column '%s', its %s: %s"), one.m_name, field, refusal);
				return false;
			}
		}
	}
	// A name or a type set: the rows' names are made of them again.
	attribute->ApplyAddedColumns();

	result.SetValue(ibT("property"), ibString(ibT("AddedColumns")));
	result.AddField(ibT("value"), SayAddedColumns(attribute));
	if (!removed.empty())
		result.AddField(ibT("removed"), ibDataValue::Array(std::move(removed)));
	return true;
}

// An attribute's properties as the walk says them — and, of one holding a model, its `Columns` among them; of one
// holding an object, the `AddedColumns` it adds to the object's sections.
void SayAttribute(ibFormAttributeValue* attribute, ibDataNode& result)
{
	const ibValueModel::ibValueModelColumnCollection* const cols = ColumnsHeld(attribute);
	if (cols == nullptr && SectionsHeld(attribute) == nullptr) {
		ibMcpSayProperties(attribute, result);
		return;
	}
	if (cols == nullptr) {
		ibDataNode walked;
		ibMcpSayProperties(attribute, walked);
		std::vector<ibDataValue> properties;
		if (const std::optional<ibDataValue> said = walked.FindField(ibT("properties"))) {
			for (const ibDataValue& one : said->AsArray())
				properties.push_back(one);
		}
		auto added = std::make_shared<ibDataNode>();
		added->SetValue(ibT("name"), ibString(ibT("AddedColumns")));
		added->SetValue(ibT("help"), ibMcpText("Columns the form adds to the rows of a tabular section of the object the "
			"attribute holds - values a row holds while the form is open, filled by the form's module (Row.<Name>), never "
			"stored with the object; a table column binds to one as to the section's own (<Section>.<Name>). Each with its "
			"Section, Name, Caption and Type, under the `id` a control bound to it names. form_set sets them whole: one "
			"given with its `id` is that one; one without is the column of that Section and Name, or a new one - a String "
			"unless its Type says otherwise; one the list leaves out goes."));
		added->AddField(ibT("editable"), ibDataValue::Bool(attribute->IsEditable()));
		added->SetValue(ibT("kind"), ibString(ibT("columns")));
		added->AddField(ibT("value"), SayAddedColumns(attribute));
		properties.push_back(ibDataValue::Child(added));
		const std::int64_t count = (std::int64_t)properties.size();
		result.AddField(ibT("properties"), ibDataValue::Array(std::move(properties)));
		result.AddField(ibT("count"), ibDataValue::Int(count));
		return;
	}

	ibDataNode walked;
	ibMcpSayProperties(attribute, walked);
	std::vector<ibDataValue> properties;
	if (const std::optional<ibDataValue> said = walked.FindField(ibT("properties"))) {
		for (const ibDataValue& one : said->AsArray())
			properties.push_back(one);
	}

	auto columns = std::make_shared<ibDataNode>();
	columns->SetValue(ibT("name"), ibString(ibT("Columns")));
	columns->SetValue(ibT("help"), ibMcpText("The columns of the value table, value tree, value list or dynamic list the "
		"attribute holds - each under the `id` a control bound to it names, a table's and a tree's with its Name, Caption, "
		"Type and Indexing. form_set sets a table's or a tree's whole: a column given with its `id` is that one, renamed "
		"when its Name differs; one without is the column of that Name, or a new one - a String unless its Type says "
		"otherwise; a column the list leaves out goes. A list's columns are what the list is, and are not set."));
	columns->AddField(ibT("editable"), ibDataValue::Bool(attribute->IsEditable() && ibIsColumnsEditable(*attribute->GetBindValue())));
	columns->SetValue(ibT("kind"), ibString(ibT("columns")));
	columns->AddField(ibT("value"), SayColumns(cols));
	properties.push_back(ibDataValue::Child(columns));

	const std::int64_t count = (std::int64_t)properties.size();
	result.AddField(ibT("properties"), ibDataValue::Array(std::move(properties)));
	result.AddField(ibT("count"), ibDataValue::Int(count));
}

// …and set whole: each entry to the column it means — by its `id` first, then by its Name among the columns no id took;
// none, a new one, as the studio's Add column makes it (a String). So a column kept keeps its id, and a control bound to
// it stays bound. A column no entry names goes, its cells with it. Each property is set by the rule every property here
// is (ibMcpSetProperty); a refusal leaves the form as it was — this is its working copy, stored only after. A list's
// columns are refused before anything is asked of them.
bool SetColumns(ibFormAttributeValue* attribute, const ibDataNode& params, ibDataNode& result, ibString& refusal)
{
	ibValueModel::ibValueModelColumnCollection* const cols = ColumnsHeld(attribute);
	if (cols == nullptr) {
		refusal = ibString::Format(ibMcpText("'%s' holds no value table, value tree, value list or dynamic list - "
			"Columns are theirs. Its Type says what it holds."), attribute->GetName());
		return false;
	}
	if (!ibIsColumnsEditable(*attribute->GetBindValue())) {
		refusal = ibString::Format(ibMcpText("The columns of '%s' are what its list is, not set here - form_set sets a "
			"value table's or a value tree's."), attribute->GetName());
		return false;
	}

	const std::optional<ibDataValue> given = params.FindField(ArgValue().Name());
	if (!given || given->Kind() != ibDataKind::Array) {
		refusal = ibMcpText("Columns take a list - one {Name, Caption, Type, Indexing} per column, with the `id` "
			"form_control gave on one there is already; an empty list leaves none.");
		return false;
	}

	struct ibWanted { ibDataNode m_entry; ibString m_name; ibValueModelColumnInfo* m_column = nullptr; };
	std::vector<ibWanted> wanted;
	std::set<const ibValueModelColumnInfo*> kept;
	for (const ibDataValue& item : given->AsArray()) {
		const std::optional<ibDataNode> entry = item.AsChild();
		if (!entry) {
			refusal = ibMcpText("Each column is an object - {Name, Caption, Type, Indexing}, with `id` on one there is "
				"already.");
			return false;
		}
		ibWanted one{ *entry, entry->GetValue<ibString>(ibT("Name")) };
		if (entry->Has(ibT("id"))) {
			const std::int32_t id = entry->GetValue<std::int32_t>(ibT("id"));
			one.m_column = cols->GetColumnById(id);
			if (one.m_column == nullptr) {
				refusal = ibString::Format(ibMcpText("'%s' has no column with id %i - form_control lists them."),
					attribute->GetName(), id);
				return false;
			}
			if (!kept.insert(one.m_column).second) {
				refusal = ibString::Format(ibMcpText("The column with id %i is given twice."), id);
				return false;
			}
			if (one.m_name.IsEmpty())
				one.m_name = one.m_column->GetColumnName();
		}
		else if (one.m_name.IsEmpty()) {
			refusal = ibMcpText("A column needs its Name - or the `id` of one there is already.");
			return false;
		}
		wanted.push_back(std::move(one));
	}
	for (ibWanted& one : wanted) {
		if (one.m_column != nullptr)
			continue;
		for (unsigned int index = 0; index < cols->GetColumnCount(); ++index) {
			ibValueModelColumnInfo* const column = cols->GetColumnInfo(index);
			if (column != nullptr && !kept.contains(column) && column->GetColumnName().IsSameAs(one.m_name, false)) {
				one.m_column = column;
				kept.insert(column);
				break;
			}
		}
	}
	for (std::size_t i = 0; i < wanted.size(); ++i) {
		for (std::size_t j = i + 1; j < wanted.size(); ++j) {
			if (wanted[i].m_name.IsSameAs(wanted[j].m_name, false)) {
				refusal = ibString::Format(ibMcpText("Two columns are called '%s'."), wanted[i].m_name);
				return false;
			}
		}
	}

	// The columns that go are counted now and taken last: a column added gets the id after the greatest one there is, so
	// it never takes the id of one that goes — a control bound to that one does not move onto it.
	std::vector<ibModelId> gone;
	std::vector<ibDataValue> removed;
	for (unsigned int index = 0; index < cols->GetColumnCount(); ++index) {
		const ibValueModelColumnInfo* const column = cols->GetColumnInfo(index);
		if (column != nullptr && !kept.contains(column)) {
			gone.push_back(column->GetColumnId());
			removed.push_back(ibDataValue::String(column->GetColumnName()));
		}
	}

	for (ibWanted& one : wanted) {
		if (one.m_column == nullptr) {
			one.m_column = cols->AddColumn(one.m_name, ibTypeDescription(g_valueStringCLSID), ibEmptyString);
			if (one.m_column == nullptr) {
				refusal = ibString::Format(ibMcpText("'%s' did not take the column '%s'."), attribute->GetName(), one.m_name);
				return false;
			}
		}
		ibPropertyObject* const properties = ColumnProperties(one.m_column);
		for (const auto& [field, value] : one.m_entry.Fields()) {
			if (field == ibT("id"))
				continue;
			ibProperty* const property = properties != nullptr ? properties->GetProperty(field) : nullptr;
			if (property == nullptr) {
				refusal = ibString::Format(ibMcpText("A column has no '%s' - form_control says what one has."), field);
				return false;
			}
			ibDataNode said;
			said.AddField(ibMcpValueArgument().Name(), value);
			ibDataNode answer;
			if (!ibMcpSetProperty(property, said, answer, refusal)) {
				refusal = ibString::Format(ibMcpText("The column '%s', its %s: %s"), one.m_name, field, refusal);
				return false;
			}
		}
	}
	for (const ibModelId id : gone)
		cols->RemoveColumn(id);

	result.SetValue(ibT("property"), ibString(ibT("Columns")));
	result.AddField(ibT("value"), SayColumns(cols));
	if (!removed.empty())
		result.AddField(ibT("removed"), ibDataValue::Array(std::move(removed)));
	return true;
}

// The attribute that keeps the form from being stored — one whose value refuses to be written (a dynamic list
// without its main table, ibValueForm::WriteAttributes), asked of each as the store asks it. Null: none does.
const ibFormAttributeValue* IncompleteAttribute(const ibValueForm* form)
{
	for (unsigned int index = 0; index < form->GetAttributeCount(); ++index) {
		const ibFormAttributeValue* const entry = form->GetAttribute(index);
		ibDataNode written;
		if (entry != nullptr && !entry->WriteProperty(written))
			return entry;
	}
	return nullptr;
}

// ⭐ STORED, OR HELD AS IT IS BEING EDITED — and which, said. A form is stored whole or not at all, so one dynamic list
// without its main table keeps the whole of it from the store, as in the studio, where an unfinished list waits in
// the editor until its source is picked. A step taken meanwhile is done, in the form under edit, and the answer says
// what is missing: refused, a list could never be added at all — form_add cannot give it a table in the same call.
// Any other failure to store refuses; `done` says what was done before it.
bool StoreForm(ibValueMetaObjectFormBase* creator, ibValueForm* form, ibDataNode& result, ibString& refusal, const ibString& done)
{
	if (creator != nullptr && creator->SaveFormData(form))
		return true;

	if (const ibFormAttributeValue* const incomplete = creator != nullptr ? IncompleteAttribute(form) : nullptr) {
		result.AddField(ibT("stored"), ibDataValue::Bool(false));
		result.SetValue(ibT("note"), ibString::Format(ibMcpText("Not stored yet: a form is stored whole, and '%s' is not "
			"whole until it has its main table - form_set {\"attribute\": \"%s\", \"property\": \"Settings\", \"value\": "
			"{\"MainTable\": <metadata id>}}. Until then this and every step after it are held only in the form being "
			"edited."), incomplete->GetName(), incomplete->GetName()));
		return true;
	}

	refusal = ibString::Format(ibMcpText("%s but the form could not be stored."), done);
	return false;
}

// ⭐⭐ WHERE A PATH STARTS — at a HOLDER: the main attribute, unless the path opens with another's name. A form holds
// more than its object — a list beside it, a composition a page shows, a value table — and an ELEMENT that is a source
// itself: a table, whose `CurrentRow` the form's other controls show. The same heads a binding opens with
// (ibBackendTypeSourceFactory::WalkSource); with an attribute alone, a table's current row was in the studio's
// picker and in form_bind, and nowhere a caller could find it (2026-12-02). `rest` is the path after the head; `named`
// says the path named it, and then the head alone is a binding: a table to a list, a grid box to a composition.
const ibBackendSourceHolder* PathHead(const ibValueForm* form, const ibString& path, ibString& rest, bool& named)
{
	const ibString first = path.BeforeFirst(ibT('.'));
	const ibBackendSourceHolder* head = form->GetAttribute(first);
	if (head == nullptr && !first.IsEmpty()) {   // …an unnamed control is no head an empty path names
		ibBackendSourceHolder* element = nullptr;
		if (const ibValueFrame* const control = form->FindControlByName(first); control != nullptr && control->ConvertToValue(element))
			head = element;
	}
	named = head != nullptr;
	rest = named ? path.AfterFirst(ibT('.')) : path;
	return named ? head : form->GetMainAttribute();
}

// ⭐⭐ THE STEPS THE VERBS ARE MADE OF — each on the form its caller opened and will store: form_add, form_set, form_bind
// and form_move take one, form_layout as many as its tree says.

// A CONTROL MADE in `parent`.
ibValueFrame* AddControl(ibValueForm* form, ibValueFrame* parent, const ibString& className, ibString& refusal)
{
	ibValueFrame* const created = form->CreateControl(className, parent);
	if (created == nullptr) {
		// The factory said no. It knows the nesting rules; repeating them here
		// would be a second copy that could disagree with the first.
		refusal = ibString::Format(
			ibMcpText("A %s cannot go there. type_list with kind=control names the classes; "
			  "form_get shows what each control already holds."), className);
	}
	return created;
}

// …TAKEN TO ITS PLACE: among the controls of its own group, or into another — asked of that group as a paste asks it
// (FilterChild), and never into the control itself or into one of its own. `moved` — it stood elsewhere.
bool MoveControl(ibValueFrame* control, ibValueFrame* into, std::int32_t position, bool& moved, ibString& refusal)
{
	ibValueFrame* const group = control->GetParent();
	if (into != group) {
		for (const ibValueFrame* up = into; up != nullptr; up = up->GetParent())
			if (up == control) {
				refusal = ibString::Format(ibMcpText("'%s' cannot go inside itself."), control->GetControlName());
				return false;
			}
		if (!into->FilterChild(control->GetClassType())) {
			refusal = ibString::Format(ibMcpText("A %s cannot go into '%s'. form_accepts says what goes where."),
				control->GetClassName(), into->GetControlName());
			return false;
		}
	}

	// Among its own: a place it has. In another group: one more — its count puts it last.
	const std::int32_t places = into != nullptr ? (std::int32_t)into->GetChildCount() + (into != group ? 1 : 0) : 0;
	if (group == nullptr || position < 0 || position >= places) {
		refusal = ibString::Format(
			ibMcpText("Position %i is past the controls of this group. Nothing was moved."), (int)position);
		return false;
	}

	moved = into != group || group->GetChildPosition(control) != (unsigned int)position;
	if (into != group) {
		// Taken off its group and put in the other as ibValueForm::PasteObject puts a copy — the SAME control, held
		// across the step: a child is owned by its parent's list.
		const ibValuePtr<ibValueFrame> keep(control);
		group->RemoveChild(control);
		control->SetParent(nullptr);
		into->AddChild(control);
		control->SetParent(into);
	}
	into->ChangeChildPosition(control, (unsigned int)position);
	return true;
}

// A PROPERTY OF A PART SET, OR AN EVENT — by its name and the `value` beside it. `called` — the part, as a refusal names it.
bool SetPart(ibPropertyObject* part, const ibString& called, const ibString& name, const ibDataNode& params,
	ibDataNode& result, ibString& refusal)
{
	// ONE RULE FOR BOTH TREES — see ibMcpSetProperty. An attribute's Type in words among them: the property takes a type
	// by its name itself (ibPropertyType::ReadNodeValue).
	if (ibProperty* const property = part->GetProperty(name))
		return ibMcpSetProperty(property, params, result, refusal, called);

	// ⭐ AN EVENT IS ADDRESSED THE SAME WAY A PROPERTY IS, so it is answered by the same verb rather than by a second one.
	// ibEvent and ibProperty are SIBLINGS — both ibBackendProperty — and form_control already lists them together; a caller
	// reading that list and then being told the name does not exist would be reading one tool's answer into another tool's
	// blind spot.
	//
	// ⚠ AND WITHOUT IT THERE IS NO MOUSE. A button could be put on a form and never given anything to do: writing a print
	// module and laying a template produced something only a script could reach. The handler is the last link between what
	// is built and what a person can press.
	//
	// The value is a plain string — the NAME of a procedure in the form's module — so this does not go through
	// ibMcpSetProperty: there is no enum, no list and no language dimension to a handler name.
	if (ibEvent* const event = part->GetEvent(name)) {
		const ibString handler = ArgValue().Text(params);
		event->SetValue(handler);

		result.SetValue(ibT("event"), name);
		result.SetValue(ibT("handler"), handler);

		// WHAT THE HANDLER RECEIVES, said here because it cannot be guessed from the event's name and decides what the
		// procedure can be written to do.
		std::vector<ibDataValue> args;
		for (const ibString& arg : event->GetArgs())
			args.push_back(ibDataValue::String(arg));
		result.AddField(ibT("arguments"), ibDataValue::Array(args));
		return true;
	}

	refusal = ibString::Format(ibMcpText("'%s' has no property or event called '%s'. form_control lists both."), called, name);
	return false;
}

// …of a control: its NAME is what a module calls it by, and on this tree it is not an ordinary property write.
bool SetControl(ibValueFrame* control, const ibString& name, const ibDataNode& params, ibDataNode& result, ibString& refusal)
{
	if (!name.IsSameAs(ibT("Name"), false))
		return SetPart(control, control->GetControlName(), name, params, result, refusal);

	control->SetControlName(ArgValue().Text(params));
	result.SetValue(ibT("property"), name);
	result.SetValue(ibT("value"), control->GetControlName());
	return true;
}

// THE BINDING OF A CONTROL — to a field (Source) or to a command (Command): it has one of the two, and no name given means it.
ibProperty* BindingNamed(const ibValueFrame* control, const ibString& name, ibString& refusal)
{
	ibProperty* const source = control->GetProperty(ibT("Source"));
	ibProperty* const binding = source != nullptr ? source : control->GetProperty(ibT("Command"));
	if (binding != nullptr && (name.IsEmpty() || binding->GetName().IsSameAs(name, false)))
		return binding;
	refusal = ibString::Format(
		ibMcpText("'%s' has no binding called '%s'. form_control lists its properties."),
		control->GetControlName(), name.IsEmpty() ? ibString(ibT("Source")) : name);
	return nullptr;
}

// ⭐⭐ …WRITTEN BY A PATH IN WORDS, AS A SCRIPT WRITES IT (ibPropertyGate::SetDataValue, as ibValueFrame::SetPropVal does): the
// holder asked, set, told — and the path read by the binding's own door. A field's is walked through what the form holds
// (ibPropertySource::SetDataValue, WalkSource): its head is one of the attributes THIS control can show (the main one unless the
// path opens with another's name — a table to a list, a grid box to a composition, by the name alone), then every segment
// through the source's own explorers, across references, as deep as the path goes. A command's — a button's Command, a bar
// command's BoundCommand — is found among the commands the form offers (ibPropertyCommandSource::SetDataValue, WalkCommand). A
// path that does not resolve raises with what is offered there — said back as the refusal, because the caller's next move is
// to pick one. An empty path unbinds, as it does for a script.
//
// 🛑 BOTH WERE WALKED HERE, a road of its own beside the engine's, and a script had none at all: a write of either was dropped
// (SetDataValue answered false and did nothing — a field's until 2026-11, a command's until 2026-12-27).
bool SetBinding(ibProperty* binding, const ibString& path, ibString& refusal)
{
	try {
		return ibPropertyGate::SetDataValue(nullptr, binding, ibValue(path), &refusal);
	}
	catch (const ibBackendInterruptException&) {
		throw;
	}
	catch (const ibCoreException& thrown) {
		refusal = thrown.GetErrorDescription();
		return false;
	}
}

// THE SETTINGS AN ATTRIBUTE CARRIES — a dynamic list's or a data composition's; none, said in `refusal`.
ibProperty* SettingsNamed(const ibValueForm* form, const ibDataNode& params, ibString& refusal)
{
	const ibFormAttributeValue* const attribute = AttributeNamed(form, ArgAttribute().Text(params), refusal);
	if (attribute == nullptr)
		return nullptr;
	ibProperty* const settings = attribute->GetProperty(ibT("Settings"));
	if (settings == nullptr)
		refusal = ibString::Format(ibMcpText("'%s' carries no settings - a dynamic list and a data composition do."), attribute->GetName());
	return settings;
}

} // namespace

bool ibMcpCompositionNamed(const ibDataNode& params, ibCompositionDescription& composition, const ibMetaData*& metaData, ibString& refusal)
{
	if (!ArgForm().Given(params)) {
		const ibValueMetaObjectTemplate* const composer = ibMcpComposerNamed(params, refusal);
		if (composer == nullptr)
			return false;
		composition = composer->GetTemplateDesc().GetCompositionDesc();
		metaData = composer->GetMetaData();
		return true;
	}

	const ibValuePtr<ibValueForm> form = OpenForm(params, refusal);
	const ibProperty* const settings = form != nullptr ? SettingsNamed(form, params, refusal) : nullptr;
	if (settings == nullptr)
		return false;
	metaData = form->GetMetaData();
	return ibBackendCompositionDescriptionMemory::ReadNode(settings->GetNodeValue(), composition, metaData);
}

bool ibMcpStoreComposition(const ibDataNode& params, const ibCompositionDescription& composition, ibDataNode& result, ibString& refusal)
{
	if (!ArgForm().Given(params)) {
		ibValueMetaObjectTemplate* const composer = ibMcpComposerNamed(params, refusal);
		if (composer == nullptr)
			return false;
		composer->SetTemplateDesc(composition);
		composer->GetMetaData()->Modify(true);
		return true;
	}

	ibValueMetaObjectFormBase* creator = nullptr;
	const ibValuePtr<ibValueForm> form = OpenForm(params, refusal, nullptr, &creator);
	ibProperty* const settings = form != nullptr ? SettingsNamed(form, params, refusal) : nullptr;
	if (settings == nullptr)
		return false;

	// SET AS form_set SETS IT: the property refuses and tells its owner by itself.
	ibDataValue said;
	if (!ibBackendCompositionDescriptionMemory::WriteNode(said, composition))
		return false;
	ibDataNode set, answer;
	set.AddField(ArgValue().Name(), said);
	if (!ibMcpSetProperty(settings, set, answer, refusal, ArgAttribute().Text(params))
		|| !StoreForm(creator, form, result, refusal, ibMcpText("The settings were set")))
		return false;
	creator->GetMetaData()->Modify(true);
	return true;
}

//---------------------------------------------------------------------------
// form_get
//---------------------------------------------------------------------------
class ibMcpToolFormGet : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_get"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("reading the form '%s'"), ibMcpNameOf(params, ArgForm().Name()));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("A form's three branches: its CONTROLS as a tree, its ATTRIBUTES (one of them "
			"the main one, through which every binding starts; a value table's or tree's with its `columns`, "
			"each with the `id` a control bound to it names and what it holds), and its COMMANDS with what "
			"each runs. The ids are what every other form verb addresses a part by.\n"
			"And its COMMAND BAR as a person will see it (`commandBar`): the standard actions, the "
			"object's own commands, and each CommandGroup of the category FormCommandBar as ONE entry "
			"with its `submenu` - the object's commands filed under it and the shared commands typed "
			"for the object this form shows; then the commands added to the bar by hand, and each "
			"Submenu added there the same way: one entry, its `submenu` the entries under it, to any "
			"depth. An entry added by hand says its `name`, what `entry` addresses it by; a control with a command bar "
			"of its own - a table's - says its `commandBar` the same way, and its id is a `bar`. form_control with "
			"`bar` reads a bar whole: its AutoFill, AutoFillLocation and ShowSearch, and every entry put on it, hidden ones and ones "
			"bound to nothing among them.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgFormOrObject(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		bool generated = false;
		ibValuePtr<ibValueForm> form = OpenObjectForm(params, refusal, generated);
		if (form == nullptr && refusal.IsEmpty())
			form = OpenForm(params, refusal, &generated);
		if (form == nullptr)
			return false;

		result.SetValue(ibT("form"), form->GetControlName());

		std::vector<ibDataValue> children;
		for (unsigned int index = 0; index < form->GetChildCount(); ++index) {
			if (ibValueFrame* child = form->GetChild(index))
				children.push_back(ControlEntry(child));
		}

		result.AddField(ibT("controls"), ibDataValue::Array(children));

		// ⭐⭐ A FORM HAS THREE BRANCHES, not one. Controls are what is seen;
		// ATTRIBUTES are what it holds (one of them the MAIN one, through which
		// every binding starts); COMMANDS are what it can do. Answering with the
		// controls alone described a third of the thing and hid the half a binding
		// or a button actually needs.
		// WHAT EACH HOLDS, named the way metadata_get names a field's type — through the one resolver that knows a
		// reference's id and a value type's alike. It decides what a control bound to it can be: a table for a list,
		// a grid box for a composition.
		const auto named = ibMetaTypeResolver(form->GetMetaData());
		const auto says = [&named](const ibTypeDescription& type) {
			ibString holds;
			for (const ibClassId& clsid : type.GetClsidList()) {
				const ibString word = named(clsid);
				if (!word.IsEmpty())
					holds << (holds.IsEmpty() ? ibT("") : ibT(", ")) << word;
			}
			return holds;
		};

		std::vector<ibDataValue> attributes;
		for (unsigned int index = 0; index < form->GetAttributeCount(); ++index) {

			ibFormAttributeValue* attribute = form->GetAttribute(index);
			if (attribute == nullptr)
				continue;

			std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
			node->AddField(ibT("id"), ibDataValue::Int(attribute->GetId()));
			node->SetValue(ibT("name"), attribute->GetName());

			if (const ibString holds = says(attribute->GetTypeDesc()); !holds.IsEmpty())
				node->SetValue(ibT("type"), holds);

			// …AND THE COLUMNS OF THE VALUE TABLE OR TREE IT HOLDS, said as the attributes are: what a column holds decides
			// what a control bound to it offers (a String one, no choice), and without them the form was read to its
			// attributes and stopped there (2026-12-07). form_control {attribute} reads them whole.
			if (ibIsColumnsEditable(*attribute->GetBindValue()))
				if (const ibValueModel::ibValueModelColumnCollection* const cols = ColumnsHeld(attribute)) {
					std::vector<ibDataValue> columns;
					for (unsigned int at = 0; at < cols->GetColumnCount(); ++at) {
						const ibValueModelColumnInfo* const column = cols->GetColumnInfo(at);
						if (column == nullptr)
							continue;
						auto entry = std::make_shared<ibDataNode>();
						entry->AddField(ibT("id"), ibDataValue::Int(column->GetColumnId()));
						entry->SetValue(ibT("name"), column->GetColumnName());
						if (const ibString holds = says(column->GetColumnType()); !holds.IsEmpty())
							entry->SetValue(ibT("type"), holds);
						columns.push_back(ibDataValue::Child(entry));
					}
					node->AddField(ibT("columns"), ibDataValue::Array(std::move(columns)));
				}

			// THE MAIN ONE IS NOT ONE OF THE OTHERS. It is the head of every
			// binding on this form, and a caller that cannot tell it apart cannot
			// build a path at all.
			if (attribute == form->GetMainAttribute())
				node->AddField(ibT("main"), ibDataValue::Bool(true));

			attributes.push_back(ibDataValue::Child(node));
		}

		result.AddField(ibT("attributes"), ibDataValue::Array(attributes));

		std::vector<ibDataValue> commands;
		for (const ibValuePtr<ibFormCommandValue>& command : form->GetFormCommands()) {

			if (!command)
				continue;

			std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();
			node->AddField(ibT("id"), ibDataValue::Int(command->GetId()));
			node->SetValue(ibT("name"), command->GetName());

			// What it RUNS. A command with no procedure is a button that does
			// nothing, and that is worth seeing without opening the module.
			const ibString procedure = command->GetProcedure();
			if (!procedure.IsEmpty())
				node->SetValue(ibT("procedure"), procedure);

			commands.push_back(ibDataValue::Child(node));
		}

		result.AddField(ibT("commands"), ibDataValue::Array(commands));

		// ⭐ THE COMMAND BAR AS IT WILL STAND (BarEntries); a table's is said with the table.
		if (ibValueCommandBar* bar = form->GetCommandBar())
			result.AddField(ibT("commandBar"), ibDataValue::Array(BarEntries(bar->BuildCommands())));

		// …AND THE PAGES BESIDE IT, on the form of an object: what the attributes it leads by are of.
		std::vector<ibFormVisualDocument::ibPage> pages;
		if (ibFormVisualDocument::GetPages(form->GetSourceObject(), pages)) {
			std::vector<ibDataValue> said;
			for (const ibFormVisualDocument::ibPage& page : pages) {
				auto node = std::make_shared<ibDataNode>();
				if (const auto* const attribute = form->GetSourceObject()->GetSourceMetaData()->FindAnyObjectByFilter<ibValueMetaObjectAttributeBase>(page.m_page, true))
					node->SetValue(ibT("name"), attribute->GetFullName());
				node->SetValue(ibT("caption"), page.m_title);
				said.push_back(ibDataValue::Child(node));
			}
			result.AddField(ibT("pages"), ibDataValue::Array(said));
		}

		// WHICH OF THE TWO THIS IS, asked of the metaobject rather than guessed
		// from the shape. A generated layout is what the platform makes from the
		// object; a stored one is what somebody arranged. They read alike and they
		// are not the same thing — arranging the first means the form stops
		// following the object it was generated from.
		result.AddField(ibT("generated"), ibDataValue::Bool(generated));

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormGet);

//---------------------------------------------------------------------------
// form_control
//---------------------------------------------------------------------------
class ibMcpToolFormControl : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_control"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("reading a control of the form '%s'"),
			ibMcpNameOf(params, ArgForm().Name()));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("One control in full: its properties with what they hold, and its EVENTS with "
			"the arguments each handler receives. An event is stored as a property of its own, "
			"so both come back together - a control's behaviour is not a separate question "
			"from its appearance. `attribute` or `command` instead of `control` reads that part the same "
			"way - an attribute's `Settings` is its list's or composition's whole schema, its `Columns` the "
			"columns of the value table, tree or list it holds, each with the `id` a control bound to it names. "
			"`bar` reads a command bar - its AutoFill, AutoFillLocation and ShowSearch, and its `entries` as the studio's tree shows "
			"them: each one's `name` and `class` (CommandBarItem, CommandBarSubmenu), a submenu's `entries` under it; "
			"with `entry`, that command or submenu - its Caption, Picture, Representation, BoundCommand and the rest.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgControl(), ArgAttribute(), ArgCommand(),
			ArgBar(), ArgEntry(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal);
		if (form == nullptr)
			return false;

		// The other two trees, read the way a control is: the same properties walk, the same events.
		if (ArgAttribute().Given(params) || ArgCommand().Given(params)) {

			ibPropertyObject* part = nullptr;
			ibFormAttributeValue* attribute = nullptr;
			if (ArgAttribute().Given(params)) {
				attribute = AttributeNamed(form, ArgAttribute().Text(params), refusal);
				if (attribute != nullptr)
					result.SetValue(ibT("attribute"), attribute->GetName());
				part = attribute;
			}
			else {
				ibFormCommandValue* command = CommandNamed(form, ArgCommand().Text(params), refusal);
				if (command != nullptr)
					result.SetValue(ibT("command"), command->GetName());
				part = command;
			}

			if (part != nullptr) {
				// An attribute's columns among its properties — of the model it holds (SayAttribute).
				if (attribute != nullptr)
					SayAttribute(attribute, result);
				else
					ibMcpSayProperties(part, result);
				SayEvents(part, result);
			}

			return part != nullptr;
		}

		// …and a command bar or an entry of it, the same walk — and a bar's or a submenu's entries as its tree.
		if (ArgBar().Given(params)) {
			ibValueCommandBar* const bar = BarNamed(form, ArgBar().Whole(params), refusal);
			if (bar == nullptr)
				return false;

			const ibValueLayerObject* part = bar;
			result.SetValue(ibT("bar"), bar->GetOwnerFrame()->GetControlName());
			if (ArgEntry().Given(params)) {
				part = EntryNamed(bar, ArgEntry().Text(params), refusal);
				if (part == nullptr)
					return false;
				result.SetValue(ibT("entry"), part->GetName());
				result.SetValue(ibT("class"), BarEntryClass(part));
				if (part->GetParent() != bar)
					result.SetValue(ibT("submenu"), part->GetParent()->GetName());
			}

			ibMcpSayProperties(part, result);
			if (part->IsLayerContainer())
				result.AddField(ibT("entries"), SayBarEntries(part));
			return true;
		}

		ibValueFrame* control = form;

		const ibFormId wanted = ArgControl().Whole(params);
		if (wanted.IsOk()) {
			control = form->FindControlById(wanted);
			if (control == nullptr) {
				refusal = ibString::Format(
					ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(wanted.GetValue()));
				return false;
			}
		}

		SayControl(control, result);

		// ⭐ THE SAME WALK THE METADATA TREE GETS — ibMcpSayProperties, because a control is an
		// ibPropertyObject exactly as a metaobject is.
		//
		// 🛑 IT WAS A SECOND, POORER COPY: name, title, editable, value, and nothing else. So a
		// control property with a CLOSED SET — an alignment, an anchor, a border style — answered
		// with the raw number it stores and no hint that only certain words are legal or what they
		// are called, while the identical property on a metaobject answered with its whole
		// vocabulary. Two walks over one idea, and the second was the one that went stale.
		ibMcpSayProperties(control, result);
		SayEvents(control, result);

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormControl);

//---------------------------------------------------------------------------
// form_add
//---------------------------------------------------------------------------
//
// ⭐ A GENERATED FORM STOPS BEING GENERATED THE MOMENT IT IS TOUCHED, and that is
// not a side effect worth hiding: a generated layout FOLLOWS the object (add an
// attribute, the field appears), an arranged one does not. So the first edit is
// the decision to take the form over, and the answer says so.
//
// WHERE A CONTROL MAY GO IS THE PLATFORM'S ANSWER, not a rule copied here. The
// factory refuses an impossible nesting by returning nothing, and that refusal is
// passed on as it stands.
//
class ibMcpToolFormAdd : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_add"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("adding a %s to the form '%s'"),
			ArgAttribute().Given(params) ? ArgAttribute().Text(params)
				: ArgCommand().Given(params) ? ArgCommand().Text(params) : ArgClassToAdd().Text(params),
			ibMcpNameOf(params, ArgForm().Name()));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Put a control on a form - a text box, a table and its columns or column groups, a notebook "
			"and its pages, a grid box, a button. type_list with kind=control names every class there is. "
			"With `attribute` it adds an ATTRIBUTE instead, of the `type` given - a dynamic list, a data composition, "
			"a value table or tree, an object - for controls to bind to (form_bind), a table's or tree's columns then "
			"set by form_set as its `Columns`; with `command`, a form COMMAND, whose "
			"Action form_set then names a procedure for. Class CommandBarItem puts a command on a command bar, as a drop "
			"onto it in the editor does: a table's (`parent`) or the form's, the command named by `path`; class "
			"CommandBarSubmenu a submenu on it. Either goes inside a submenu of that bar `submenu` names. A bar may be laid "
			"whole by hand too, in an order of its own: its AutoFill off (form_set with `bar`), the standard commands "
			"by their paths (Form.Update, Form.Help) among the form's. The form is "
			"SAVED afterwards, so a generated layout becomes a stored one and stops following the object.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgClassToAdd(), ArgParent(), ArgName(),
			ArgAttribute(), ArgType(), ArgCommand(), ArgPath(), ArgSubmenu(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibValueMetaObjectFormBase* creator = nullptr;
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal, nullptr, &creator);
		if (form == nullptr)
			return false;

		// ⭐ THE OTHER TWO TREES — the studio's "add" on its attribute tree and on its command tree.
		if (ArgAttribute().Given(params) || ArgCommand().Given(params)) {

			bool added = ArgAttribute().Given(params)
				? AddAttribute(form, params, result, refusal)
				: AddCommand(form, params, result, refusal);

			if (added && !StoreForm(creator, form, result, refusal, ibMcpText("It was added")))
				added = false;
			if (added)
				creator->GetMetaData()->Modify(true);

			return added;
		}

		const ibString className = ArgClassToAdd().Text(params);
		if (className.IsEmpty()) {
			refusal = ibMcpText("Which class? type_list with kind=control names them - or name an `attribute` or a "
				"`command` to add one of those.");
			return false;
		}

		ibValueFrame* parent = form;
		const ibFormId into = ArgParent().Whole(params);
		if (into.IsOk()) {
			parent = form->FindControlById(into);
			if (parent == nullptr) {
				refusal = ibString::Format(
					ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(into.GetValue()));
				return false;
			}
		}

		// ⭐ A COMMAND OR A SUBMENU ON A BAR — no control: an entry of the bar `parent` holds, stored with the form as a
		// control is.
		const bool barItem = className.IsSameAs(ibT("CommandBarItem"), false);
		if (barItem || className.IsSameAs(ibT("CommandBarSubmenu"), false)) {
			if (!parent->HasCommandBar()) {
				refusal = ibString::Format(ibMcpText("'%s' shows no command bar of its own - a table bound to the form's "
					"main attribute is served by the form's: omit `parent`."), parent->GetControlName());
				return false;
			}
			if (!(barItem ? AddBarItem(form, parent, params, result, refusal) : AddBarSubmenu(parent, params, result, refusal))
				|| !StoreForm(creator, form, result, refusal, ibMcpText("It was added")))
				return false;
			creator->GetMetaData()->Modify(true);
			return true;
		}

		ibValueFrame* const created = AddControl(form, parent, className, refusal);
		if (created == nullptr)
			return false;

		// ⚠ THE NAME ONLY — NO TITLE. An empty Title is what a bound control shows its binding's caption by (a field's
		// synonym, a command's caption), and the studio writes none; a title made here from the name hid them —
		// "Tmp button" on a command button, "Col client" over a bound column (2026-11-14).
		const ibString name = ArgName().Text(params);
		if (!name.IsEmpty())
			created->SetControlName(name);

		// ⚠ SAVED, OR IT NEVER HAPPENED. The value form is ours for the length of
		// this call; the application keeps the LAYOUT, and nothing reaches it
		// until the form is written back.
		if (!StoreForm(creator, form, result, refusal, ibMcpText("The control was added")))
			return false;

		creator->GetMetaData()->Modify(true);

		result.AddField(ibT("added"), ibDataValue::Bool(true));
		SayControl(created, result);

		// Added, saved and shown to nobody — a sheet without a source stood on an open form as an empty page (2026-12-28).
		if (!created->IsVisible())
			result.SetValue(ibT("note"), ibMcpText("It is not shown as it stands: a control that needs a source is not shown "
				"without one. form_bind gives it one - an attribute of the form (form_add with `attribute` makes it) or a "
				"field of its object."));

		return true;
	}

private:

	// The studio's add on its attribute tree — NAMED and TYPED in the one call, which is what a caller putting a
	// list or a report beside the object means. Made as the studio makes one — String — and the type said is then
	// set as the inspector sets it, through the Type property: the property takes a type by its name itself.
	static bool AddAttribute(ibValueForm* form, const ibDataNode& params, ibDataNode& result, ibString& refusal)
	{
		const ibString name = ArgAttribute().Text(params);
		if (name.IsEmpty() || !form->IsAttributeNameUnique(name)) {
			refusal = name.IsEmpty() ? ibString(ibMcpText("An attribute needs a name."))
				: ibString::Format(ibMcpText("The form already has an attribute '%s'."), name);
			return false;
		}

		ibFormAttributeValue* entry = form->AttachAttribute(form->MakeAttribute(name));

		if (ArgType().Given(params)) {
			ibDataNode typed;
			typed.AddField(ibT("value"), ibDataValue::String(ArgType().Text(params)));
			ibDataNode said;
			try {
				if (!ibMcpSetProperty(entry->GetProperty(ibT("Type")), typed, said, refusal)) {
					form->DetachAttribute(entry);   // refused whole: an attribute of another type than asked is not added
					return false;
				}
			}
			catch (...) {
				form->DetachAttribute(entry);   // …and a type that THREW is refused the same way: attached here, taken off here
				throw;
			}
		}

		result.AddField(ibT("added"), ibDataValue::Bool(true));
		result.SetValue(ibT("attribute"), entry->GetName());
		result.AddField(ibT("id"), ibDataValue::Int(entry->GetId()));
		return true;
	}

	// …and on its command tree: a command NAMED here, its Action empty until form_set names the procedure it runs.
	static bool AddCommand(ibValueForm* form, const ibDataNode& params, ibDataNode& result, ibString& refusal)
	{
		const ibString name = ArgCommand().Text(params);
		if (name.IsEmpty() || !form->IsFormCommandNameUnique(name)) {
			refusal = name.IsEmpty() ? ibString(ibMcpText("A command needs a name."))
				: ibString::Format(ibMcpText("The form already has a command '%s'."), name);
			return false;
		}

		const ibFormCommandValue* command = form->AddFormCommand(name, ibEmptyString);

		result.AddField(ibT("added"), ibDataValue::Bool(true));
		result.SetValue(ibT("command"), command->GetName());
		result.AddField(ibT("id"), ibDataValue::Int(command->GetId()));
		return true;
	}

	// …and on a command bar, as a drop onto one in the editor (ibFormDesignView::CreateCommandButton): a new item of the
	// bar of `owner` — a table's, the form's — or of its submenu `submenu` names, wired by `path` as form_bind wires a
	// button's Command. Its Caption is left unset, as the drop leaves it: the command supplies its look.
	static bool AddBarItem(ibValueForm* form, ibValueFrame* owner, const ibDataNode& params, ibDataNode& result,
		ibString& refusal)
	{
		const ibString wanted = ArgPath().Text(params);
		if (wanted.IsEmpty()) {
			refusal = ibMcpText("Which command? Name it as `path`, as the studio's picker offers it - 'Form.Close'.");
			return false;
		}
		const ibString submenu = ArgSubmenu().Text(params);
		ibValueCommandBarItem* item = submenu.IsEmpty() ? owner->GetCommandBar()->AddCommandItem()
			: owner->GetCommandBar()->AddCommandItem(submenu);   // fresh unique name + SetBar
		if (item == nullptr) {
			refusal = NoSubmenu(owner, submenu);
			return false;
		}

		ibProperty* const binding = item->GetProperty(ibT("BoundCommand"));
		if (!SetBinding(binding, wanted, refusal) || !NameBarEntry(item, params, refusal)) {
			TakeOffBarEntry(item);
			return false;
		}

		SayBarEntry(owner, item, submenu, result);
		ibValue bound;
		binding->GetDataValue(bound);
		result.SetValue(ibT("command"), bound.GetString());
		return true;
	}

	// …a submenu there, as the editor's palette adds one: empty, its caption its name until one is set (form_set).
	static bool AddBarSubmenu(ibValueFrame* owner, const ibDataNode& params, ibDataNode& result, ibString& refusal)
	{
		const ibString submenu = ArgSubmenu().Text(params);
		ibValueCommandBarSubmenu* added = submenu.IsEmpty() ? owner->GetCommandBar()->AddSubmenu()
			: owner->GetCommandBar()->AddSubmenu(submenu);
		if (added == nullptr) {
			refusal = NoSubmenu(owner, submenu);
			return false;
		}

		if (!NameBarEntry(added, params, refusal)) {
			TakeOffBarEntry(added);
			return false;
		}

		SayBarEntry(owner, added, submenu, result);
		return true;
	}

	// The name asked for, written as the inspector writes one: one taken on the bar, or empty, is refused as there.
	static bool NameBarEntry(ibValueLayerObject* entry, const ibDataNode& params, ibString& refusal)
	{
		const ibString name = ArgName().Text(params);
		if (name.IsEmpty())
			return true;
		ibDataNode named;
		named.AddField(ibT("value"), ibDataValue::String(name));
		ibDataNode said;
		return ibMcpSetProperty(entry->GetProperty(ibT("Name")), named, said, refusal);
	}

	static ibString NoSubmenu(const ibValueFrame* owner, const ibString& submenu)
	{
		return ibString::Format(ibMcpText("The command bar of '%s' has no submenu '%s' - form_get shows its entries, a "
			"submenu one with a `submenu`."), owner->GetControlName(), submenu);
	}

	static void SayBarEntry(const ibValueFrame* owner, const ibValueLayerObject* entry, const ibString& submenu,
		ibDataNode& result)
	{
		result.AddField(ibT("added"), ibDataValue::Bool(true));
		result.SetValue(ibT("bar"), owner->GetControlName());
		if (!submenu.IsEmpty())
			result.SetValue(ibT("submenu"), submenu);
		result.SetValue(ibT("name"), entry->GetName());
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormAdd);

//---------------------------------------------------------------------------
// form_set
//---------------------------------------------------------------------------
class ibMcpToolFormSet : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_set"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("setting %s on a control of '%s'"),
			ArgProperty().Text(params),
			ibMcpNameOf(params, ArgForm().Name()));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Set one property of one control - its caption, its width, what it is BOUND "
			"to - or one EVENT, whose value is the name of a procedure in the form's module. "
			"form_control lists both and what each holds now; a property whose values are a "
			"closed set is set by its word, and one that holds several (`select: multiple`) by an array "
			"of them - the whole set, an empty array clears it. `FeatureOptions` is such a set: the "
			"feature options a control is available under; while all of them are off it is not available - "
			"neither shown nor offered, and neither is what it holds.\n"
			"A PICTURE goes in `value` in its own shape, the one form_control reads it in: {Type: 1, ClassId} "
			"for an engine picture (picture_list -> engine `id`), {Type: 2, Guid} for one the application "
			"declares (picture_list -> application `guid`), {Type: 3, Image: {Name, Buffer, Width, Height}} "
			"for an image of its own - Buffer is the PNG file's bytes in base64 written \"base64:<...>\".\n"
			"`attribute` or `command` instead of `control` sets that part the same way: an attribute's Type in words "
			"(DynamicList, DataComposition, ValueTable, ValueTree, CatalogRef.Goods), its `Settings` - a list's or a "
			"composition's whole schema, in the shape report_get answers and form_control reads it in; a value "
			"table's or tree's `Columns` - all of them, a list of {Name, Caption, Type, Indexing}: one with the `id` "
			"form_control gave is that column, renamed when its Name differs; one without is the column of that Name, "
			"or a new one - a String unless its Type says otherwise; a column the list leaves out goes, its cells "
			"with it. An object attribute's `AddedColumns` - all of them, a list of {Section, Name, Caption, Type}: columns "
			"the form adds of its own to the rows of a tabular section of its object, kept with the form and not in the "
			"object, matched by `id` and then by Section and Name; one the list leaves out goes. A command's Caption, Picture, ModifiesData (on - it is greyed in a form only viewed), and its "
			"event `Action`.\n"
			"`bar` instead sets a COMMAND BAR's: AutoFill (off - the bar holds only what was put on it; on - a command "
			"put on it by hand is not filled in beside it, so a standard command is left out by adding it and setting its "
			"Visible off), AutoFillLocation (Right - the commands put on it by hand stand first, the filled in ones to the right of "
			"them) and ShowSearch; with `entry`, that command's or submenu's - Name (free on the whole bar), Caption, Picture, "
			"Representation, Tooltip, Enabled, Visible, Default, Checked (drawn pressed), FeatureOptions. A command's "
			"BoundCommand is bound by form_bind.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgControl(), ArgAttribute(), ArgCommand(),
			ArgBar(), ArgEntry(), ArgProperty(), ArgValue(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibValueMetaObjectFormBase* creator = nullptr;
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal, nullptr, &creator);
		if (form == nullptr)
			return false;

		// WHICH PART: an attribute or a form command by name, a command bar or an entry of it, else a control by its id -
		// none, the form itself.
		ibValueFrame* control = nullptr;
		ibFormAttributeValue* attribute = nullptr;
		ibFormCommandValue* command = nullptr;
		ibValueLayerObject* layer = nullptr;
		ibPropertyObject* part = nullptr;

		if (ArgAttribute().Given(params))
			part = attribute = AttributeNamed(form, ArgAttribute().Text(params), refusal);
		else if (ArgCommand().Given(params))
			part = command = CommandNamed(form, ArgCommand().Text(params), refusal);
		else if (ArgBar().Given(params)) {
			ibValueCommandBar* const bar = BarNamed(form, ArgBar().Whole(params), refusal);
			if (bar != nullptr)
				layer = ArgEntry().Given(params) ? EntryNamed(bar, ArgEntry().Text(params), refusal) : bar;
			part = layer;
		}
		else {
			control = form;
			const ibFormId wanted = ArgControl().Whole(params);
			if (wanted.IsOk()) {
				control = form->FindControlById(wanted);
				if (control == nullptr)
					refusal = ibString::Format(
						ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(wanted.GetValue()));
			}
			part = control;
		}

		if (part == nullptr)
			return false;

		const ibString name = ArgProperty().Text(params);

		if (control != nullptr) {
			if (!SetControl(control, name, params, result, refusal))
				return false;
		}
		// An attribute's NAME is a module VARIABLE, bound again under the new one - the form's rename, as the
		// studio's tree renames it. A command's is a property its own guard keeps unique.
		else if (name.IsSameAs(ibT("Name"), false) && attribute != nullptr) {
			if (!form->RenameAttribute(attribute, ArgValue().Text(params))) {
				refusal = ibString::Format(ibMcpText("'%s' cannot be called '%s' - the name is empty or another "
					"attribute has it."), attribute->GetName(), ArgValue().Text(params));
				return false;
			}
			result.SetValue(ibT("property"), name);
			result.SetValue(ibT("value"), attribute->GetName());
		}
		// …and its COLUMNS are the model's it holds, which no property of it holds: set whole (SetColumns).
		else if (name.IsSameAs(ibT("Columns"), false) && attribute != nullptr) {
			if (!SetColumns(attribute, params, result, refusal))
				return false;
		}
		// …and the columns it adds to its object's sections, kept with it: set whole too (SetAddedColumns).
		else if (name.IsSameAs(ibT("AddedColumns"), false) && attribute != nullptr) {
			if (!SetAddedColumns(attribute, params, result, refusal))
				return false;
		}
		else {
			const ibString called = attribute != nullptr ? attribute->GetName()
				: command != nullptr ? command->GetName()
				: !layer->GetName().IsEmpty() ? layer->GetName() : layer->GetString();
			if (!SetPart(part, called, name, params, result, refusal))
				return false;
		}

		if (!StoreForm(creator, form, result, refusal, ibMcpText("The property was set")))
			return false;

		creator->GetMetaData()->Modify(true);
		return true;
	}

};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormSet);

//---------------------------------------------------------------------------
// form_remove
//---------------------------------------------------------------------------
class ibMcpToolFormRemove : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_remove"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("removing a control from '%s'"),
			ibMcpNameOf(params, ArgForm().Name()));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Take a control off a form, with everything inside it - the other half of "
			"form_add, so a wrong step can be undone without a person opening the editor. `attribute` or "
			"`command` instead of `control` takes that off: the controls bound to it are left showing nothing. `bar` "
			"and `entry` take a command or a submenu off a command bar, a submenu with everything under it.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgControl(), ArgAttribute(), ArgCommand(),
			ArgBar(), ArgEntry(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibValueMetaObjectFormBase* creator = nullptr;
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal, nullptr, &creator);
		if (form == nullptr)
			return false;

		// Named before it goes, because afterwards there is nothing left to name.
		ibString name;

		if (ArgAttribute().Given(params) || ArgCommand().Given(params)) {

			ibFormAttributeValue* attribute = ArgAttribute().Given(params)
				? AttributeNamed(form, ArgAttribute().Text(params), refusal) : nullptr;
			ibFormCommandValue* command = ArgCommand().Given(params) && attribute == nullptr && refusal.IsEmpty()
				? CommandNamed(form, ArgCommand().Text(params), refusal) : nullptr;

			if (attribute == nullptr && command == nullptr)
				return false;

			// The studio's removal on either tree: an attribute leaves the form with its module variable unbound,
			// a command with the buttons that ran it resolving to nothing.
			name = attribute != nullptr ? attribute->GetName() : command->GetName();
			if (attribute != nullptr)
				form->DetachAttribute(attribute);
			else
				form->DeleteFormCommand(name);
		}
		// …and an entry of a command bar, by its holder — the bar or a submenu — with all it holds. The bar itself is part
		// of its control and goes only with it.
		else if (ArgBar().Given(params)) {
			ibValueCommandBar* const bar = BarNamed(form, ArgBar().Whole(params), refusal);
			if (bar == nullptr)
				return false;
			if (!ArgEntry().Given(params)) {
				refusal = ibMcpText("Which entry? A command bar is part of its control and goes only with it - name the "
					"command or submenu to take off as `entry` (form_control with `bar` lists them).");
				return false;
			}
			ibValueLayerObject* const entry = EntryNamed(bar, ArgEntry().Text(params), refusal);
			if (entry == nullptr)
				return false;

			name = entry->GetName();
			TakeOffBarEntry(entry);
		}
		else {
			const ibFormId wanted = ArgControl().Whole(params);
			ibValueFrame* control = form->FindControlById(wanted);
			if (control == nullptr) {
				refusal = ibString::Format(
					ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(wanted.GetValue()));
				return false;
			}

			name = control->GetControlName();
			form->RemoveControl(control);
		}

		if (!StoreForm(creator, form, result, refusal, ibMcpText("It was removed")))
			return false;

		creator->GetMetaData()->Modify(true);

		result.AddField(ibT("removed"), ibDataValue::Bool(true));
		result.SetValue(ibT("name"), name);

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormRemove);

//---------------------------------------------------------------------------
// form_move — the order of a control among its siblings, or its place in another group
//---------------------------------------------------------------------------
//
// The same question metadata_move answers for an application's objects, asked of a form: which
// control comes first in its group, which column stands left in a table, which page opens first —
// and which group it stands in: a field taken into a Layout to make two columns of a header. The
// editor does it with a drag; this is the drag.
//
class ibMcpToolFormMove : public ibMcpTool {

	static const ibArg& ArgPosition()
	{
		static const ibArg s_a(ibT("position"), ibArg::Kind::Whole,
			ibMcpText("Where the control goes among the controls of its group, counted from 0; in another "
				"group, its count puts it last. A command bar's `entry` the same, among the entries of its holder."),
			/*required*/ true);
		return s_a;
	}

	// …and a command bar's entry's: the submenu it goes into, or the bar itself — the adding verb's word for it.
	static const ibArg& ArgSubmenuToMove()
	{
		static const ibArg s_a(ibT("submenu"), ibArg::Kind::Text,
			ibMcpText("With `bar` and `entry`: the submenu to move it into, by name; empty for the bar itself. "
				"Omitted: it stays where it is."));
		return s_a;
	}

	// The MOVING verb's parent — the same name as the adding one's, and omitted it means the group the control is in.
	static const ibArg& ArgParentToMove()
	{
		static const ibArg s_a(ibT("parent"), ibArg::Kind::Whole,
			ibMcpText("The group to move it into - a Layout, a Page - from form_get; 0 for the form itself. "
				"Omitted: it stays in its own group."));
		return s_a;
	}

public:

	ibString GetName() const override { return ibT("form_move"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("moving a control on '%s'"),
			ibMcpNameOf(params, ArgForm().Name()));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Change the place of a control among the controls of its group - the order of the "
			"fields in a group, of the columns in a table, of the pages - or, with `parent`, move it into "
			"another group: a field into a Layout, a Layout onto a Page. `position` is its place there, "
			"from 0. The control stays the same one - its id, its name, its binding. Answers whether it "
			"moved; form_get shows the order. `bar` and `entry` move a command or a submenu of a command bar the same "
			"way: among its siblings, or with `submenu` into a submenu or onto the bar itself.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgControl(), ArgPosition(), ArgParentToMove(),
			ArgBar(), ArgEntry(), ArgSubmenuToMove(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibValueMetaObjectFormBase* creator = nullptr;
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal, nullptr, &creator);
		if (form == nullptr)
			return false;

		if (ArgBar().Given(params))
			return MoveEntry(creator, form, params, result, refusal);

		const ibFormId wanted = ArgControl().Whole(params);
		ibValueFrame* control = form->FindControlById(wanted);
		if (control == nullptr) {
			refusal = ibString::Format(
				ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(wanted.GetValue()));
			return false;
		}

		ibValueFrame* into = control->GetParent();
		if (ArgParentToMove().Given(params)) {
			const ibFormId intoId = ArgParentToMove().Whole(params);
			into = !intoId.IsOk() || intoId == form->GetControlId()
				? static_cast<ibValueFrame*>(form) : form->FindControlById(intoId);
			if (into == nullptr) {
				refusal = ibString::Format(
					ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(intoId.GetValue()));
				return false;
			}
		}

		bool moved = false;
		if (!MoveControl(control, into, (std::int32_t)ArgPosition().Whole(params), moved, refusal))
			return false;

		if (moved) {
			if (!StoreForm(creator, form, result, refusal, ibMcpText("The control was moved")))
				return false;
			// The application the form BELONGS to — asked of its creator, not of whichever is active.
			if (ibMetaData* const metaData = creator->GetMetaData())
				metaData->Modify(true);
		}

		result.SetValue(ibT("name"), control->GetControlName());
		result.AddField(ibT("moved"), ibDataValue::Bool(moved));

		return true;
	}

private:

	// ⭐ AN ENTRY OF A COMMAND BAR, moved as a control is: among its siblings (ibValueLayerObject::ChangeChildPosition), or
	// into another holder — a submenu, the bar itself — taken off, added and placed, never into itself or a submenu of its
	// own. Its name stays: one namespace on the whole bar.
	static bool MoveEntry(ibValueMetaObjectFormBase* creator, ibValueForm* form, const ibDataNode& params,
		ibDataNode& result, ibString& refusal)
	{
		ibValueCommandBar* const bar = BarNamed(form, ArgBar().Whole(params), refusal);
		if (bar == nullptr)
			return false;
		if (!ArgEntry().Given(params)) {
			refusal = ibMcpText("Which entry? Name the command or submenu of the bar to move as `entry` (form_control "
				"with `bar` lists them).");
			return false;
		}
		ibValueLayerObject* const entry = EntryNamed(bar, ArgEntry().Text(params), refusal);
		if (entry == nullptr)
			return false;

		ibValueLayerObject* const holder = entry->GetParent();
		ibValueLayerObject* into = holder;
		if (ArgSubmenuToMove().Given(params)) {
			const ibString submenu = ArgSubmenuToMove().Text(params);
			into = submenu.IsEmpty() ? bar : SubmenuNamed(bar, submenu, refusal);
			if (into == nullptr)
				return false;
			for (const ibValueLayerObject* up = into; up != nullptr; up = up->GetParent())
				if (up == entry) {
					refusal = ibString::Format(ibMcpText("'%s' cannot go inside itself."), entry->GetName());
					return false;
				}
		}

		// Among its own: a place it has. In another holder: one more — its count puts it last.
		const std::int32_t position = (std::int32_t)ArgPosition().Whole(params);
		const std::int32_t places = (std::int32_t)into->GetChildCount() + (into != holder ? 1 : 0);
		if (position < 0 || position >= places) {
			refusal = ibString::Format(
				ibMcpText("Position %i is past the entries there. Nothing was moved."), (int)position);
			return false;
		}

		bool moved = into != holder;
		if (moved) {
			// The SAME entry, held across the step: a child is owned by its holder's list.
			const ibValuePtr<ibValueLayerObject> keep(entry);
			holder->RemoveChild(entry);
			entry->SetParent(into);
			into->AddChild(entry);
			into->ChangeChildPosition(entry, (unsigned int)position);
		}
		else {
			moved = holder->GetChildPosition(entry) != (unsigned int)position;
			holder->ChangeChildPosition(entry, (unsigned int)position);
		}

		if (moved) {
			if (!StoreForm(creator, form, result, refusal, ibMcpText("The entry was moved")))
				return false;
			if (ibMetaData* const metaData = creator->GetMetaData())
				metaData->Modify(true);
		}

		result.SetValue(ibT("name"), entry->GetName());
		if (entry->GetParent() != bar)
			result.SetValue(ibT("submenu"), entry->GetParent()->GetName());
		result.AddField(ibT("moved"), ibDataValue::Bool(moved));
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormMove);

//---------------------------------------------------------------------------
// form_layout — a part of a form drawn in one call, from a tree of what stands in what
//---------------------------------------------------------------------------
//
// ⭐ A FORM IS THOUGHT OF AS A TREE — a header of two columns, pages under it, a table on each — and was drawn a step at
// a time: a control, its name, its binding, each property, each a call that opened the form, stored it and closed it
// again. Eighteen forms took fifty seconds and four hundred calls (2026-12-25), and one refused in the middle left the
// form half drawn. Here the tree is said whole, taken with the same steps (AddControl, MoveControl, BindControl,
// SetControl), and stored once — or, refused anywhere, taken back (ibUndo).
//
class ibMcpToolFormLayout : public ibMcpTool {

	static const ibArg& ArgItems()
	{
		static const ibArg s_a(ibT("items"), ibArg::Kind::Many,
			ibMcpText("What stands in the group, in order, each an object: `class` - a control to make (Layout, Field, Table, "
				"TableColumn, Pages, Page, Button, Static...) - or `control`, the id of one already on the form to take "
				"here, itself, with its binding and all in it; `name`; `path` - what a control made here is bound to, as form_bind "
				"takes one: a field's, a table's, a column's Source, a button's Command; `items` - what stands in it, the same again; and any "
				"property or event of it by its own name, the value as form_set takes it."),
			/*required*/ true);
		return s_a;
	}

public:

	ibString GetName() const override { return ibT("form_layout"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("laying out the form '%s'"), ibMcpNameOf(params, ArgForm().Name()));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Draw a form, or a group of it, in ONE call - a tree of what stands in what, instead of a form_add, "
			"form_bind and form_set for every control. `items` go into `parent` (omitted: the form) after what it holds "
			"already, in the order written:\n"
			"{\"form\": 1840, \"items\": [{\"class\": \"Layout\", \"name\": \"Header\", \"Grouping\": \"Horizontal\", "
			"\"items\": [{\"class\": \"Field\", \"name\": \"Number\", \"path\": \"Object.Number\"}, {\"control\": 27}]}, "
			"{\"class\": \"Button\", \"name\": \"Fill\", \"path\": \"FillByStock\"}]}\n"
			"Each item is taken in this order: made (or taken from where it stands), bound, its properties and events set, "
			"what is in it placed. A control the platform generated is best TAKEN by its id - it comes with its binding and, a "
			"table, with its columns; form_get lists them. Names, properties and their words are form_accepts' and "
			"form_control's. All or nothing: refused anywhere, the refusal names the item by its place in the tree and the "
			"form is as it was. The attributes and form commands a path names are there first (form_add). form_remove takes "
			"off what is not wanted. The answer is the tree again with every control's id.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgParent(), ArgItems(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibValueMetaObjectFormBase* creator = nullptr;
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal, nullptr, &creator);
		if (form == nullptr)
			return false;

		ibValueFrame* parent = form;
		const ibFormId into = ArgParent().Whole(params);
		if (into.IsOk()) {
			parent = form->FindControlById(into);
			if (parent == nullptr) {
				refusal = ibString::Format(
					ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(into.GetValue()));
				return false;
			}
		}

		ibUndo undo;
		if (!PlaceItems(form, parent, params, result, undo, refusal)) {
			refusal += ibMcpText(" Nothing was placed.");
			return false;
		}

		if (!StoreForm(creator, form, result, refusal, ibMcpText("The items were placed")))
			return false;
		undo.Clear();

		creator->GetMetaData()->Modify(true);
		return true;
	}

private:

	// ⭐ WHAT WAS DONE, TAKEN BACK from the last step to the first, unless it was stored. In a studio the form a verb is given
	// is the one its editor shows (ibMetaData::GetCompileCache), so a tree refused half way down would stay half drawn in
	// front of the person — and be stored by their next step. Gone on every way out, a property that threw included.
	class ibUndo {
	public:
		~ibUndo()
		{
			for (auto step = m_steps.rbegin(); step != m_steps.rend(); ++step) {
				try { (*step)(); }
				catch (const ibCoreException&) {}   // the steps before it are taken back all the same
			}
		}
		void Add(std::function<void()> step) { m_steps.push_back(std::move(step)); }
		void Clear() { m_steps.clear(); }
	private:
		std::vector<std::function<void()>> m_steps;
	};

	// The `items` of `holder` — the call or an item — each put in `group` after what it holds, and said into `placed`.
	static bool PlaceItems(ibValueForm* form, ibValueFrame* group, const ibDataNode& holder, ibDataNode& placed, ibUndo& undo,
		ibString& refusal)
	{
		const auto items = holder.FindField(ArgItems().Name());
		if (!items)
			return true;
		if (items->Kind() != ibDataKind::Array) {
			refusal = ibMcpText("`items` is a list of objects.");
			return false;
		}

		std::vector<ibDataValue> said;
		for (const ibDataValue& entry : items->AsArray()) {
			const std::optional<ibDataNode> item = entry.AsChild();
			std::shared_ptr<ibDataNode> one = std::make_shared<ibDataNode>();
			if (!item)
				refusal = ibMcpText("each of `items` is an object with a `class` or a `control`.");
			if (!item || !PlaceItem(form, group, *item, *one, undo, refusal)) {
				// WHERE — the way down to it, built as the refusal climbs back out: `Header: Number: There is no …`.
				ibString called = item ? ArgName().Text(*item) : ibString();
				if (called.IsEmpty())
					called = ibString::Format(ibMcpText("item %u"), static_cast<unsigned>(said.size() + 1));
				refusal = called + ibT(": ") + refusal;
				return false;
			}
			said.push_back(ibDataValue::Child(one));
		}
		placed.AddField(ArgItems().Name(), ibDataValue::Array(said));
		return true;
	}

	static bool PlaceItem(ibValueForm* form, ibValueFrame* group, const ibDataNode& item, ibDataNode& placed, ibUndo& undo,
		ibString& refusal)
	{
		ibValueFrame* control = nullptr;
		const bool taken = ArgControl().Given(item);
		if (taken) {
			control = form->FindControlById(ArgControl().Whole(item));
			if (control == nullptr) {
				refusal = ibString::Format(ibMcpText("This form has no control with id %lld. form_get lists them."),
					static_cast<long long>(ArgControl().Whole(item)));
				return false;
			}
			if (ArgPath().Given(item)) {
				refusal = ibMcpText("a control taken comes with its binding - form_bind binds it anew.");
				return false;
			}
			ibValueFrame* const from = control->GetParent();
			const std::int32_t position = from != nullptr ? (std::int32_t)from->GetChildPosition(control) : 0;
			const std::int32_t last = (std::int32_t)group->GetChildCount() - (from == group ? 1 : 0);
			bool moved = false;
			if (!MoveControl(control, group, last, moved, refusal))
				return false;
			undo.Add([control, from, position]() {
				bool back = false;
				ibString said;
				MoveControl(control, from, position, back, said);
			});
		}
		else {
			const ibString className = ArgClassToAdd().Text(item);
			if (className.IsEmpty()) {
				refusal = ibMcpText("it says neither the `class` to make nor the `control` to take.");
				return false;
			}
			control = AddControl(form, group, className, refusal);
			if (control == nullptr)
				return false;
			undo.Add([form, control]() { form->RemoveControl(control); });
		}

		if (ArgPath().Given(item)) {
			ibProperty* const binding = BindingNamed(control, ibEmptyString, refusal);
			if (binding == nullptr || !SetBinding(binding, ArgPath().Text(item), refusal))
				return false;
		}

		// THE REST IS THE CONTROL'S OWN — every other word a property or an event of it, its `name` among them.
		for (const auto& [word, value] : item.Fields()) {
			if (word == ArgControl().Name() || word == ArgClassToAdd().Name() || word == ArgPath().Name() || word == ArgItems().Name())
				continue;
			if (taken)
				AddUndo(undo, control, word);
			ibDataNode given, answered;
			given.AddField(ArgValue().Name(), value);
			if (!SetControl(control, word, given, answered, refusal))
				return false;
		}

		SayControl(control, placed);
		return PlaceItems(form, control, item, placed, undo, refusal);
	}

	// …what a word of a control taken says now, to be said again: a control made here goes with all it was told.
	static void AddUndo(ibUndo& undo, ibValueFrame* control, const ibString& word)
	{
		if (word.IsSameAs(ibT("Name"), false))
			undo.Add([control, name = control->GetControlName()]() { control->SetControlName(name); });
		else if (ibProperty* const property = control->GetProperty(word))
			undo.Add([property, held = property->GetNodeValue()]() {
				ibPropertyGate::SetValue(property->GetPropertyObject(), property, held);
			});
		else if (ibEvent* const event = control->GetEvent(word))
			undo.Add([event, held = event->GetValue()]() { event->SetValue(held); });
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormLayout);

//---------------------------------------------------------------------------
// form_attribute
//---------------------------------------------------------------------------
//
// ⭐⭐ WHICH ATTRIBUTE THE FORM IS ABOUT — and it was the one thing here a mouse could do and a
// tool could not. `form_get` already SAYS which one is main (`main: true` beside its name), and
// nothing could change it: the studio does it from the attribute panel
// (ibAttributeTree::OnSetMain), and every road from this side was read-only.
//
// 🛑 WHY IT MATTERS MORE THAN IT SOUNDS. The main attribute is the head of every binding on the
// form and the source its controls render against — changing it moves what the whole form is
// about. A form built by a tool therefore got whichever attribute happened to be created first and
// stayed that way forever.
//
// ⚠ AND IT IS A TOGGLE, exactly as the panel's own command is: naming the current main with
// `main: false` clears it, leaving the form with no main - which is a legitimate state (the
// controls then get their own command bar back), not an error.
//
class ibMcpToolFormAttribute : public ibMcpTool {

	static const ibArg& ArgAttribute()
	{
		static const ibArg s_a(ibT("attribute"), ibArg::Kind::Text,
			ibMcpText("The attribute, by NAME - form_get lists them, and marks the one that is main."),
			/*required*/ true);
		return s_a;
	}

	static const ibArg& ArgMain()
	{
		static const ibArg s_a(ibT("main"), ibArg::Kind::Flag,
			ibMcpText("Make this the form's MAIN attribute. On by default; `false` on the one that "
				  "currently is clears it, leaving the form without a main."));
		return s_a;
	}

public:

	ibString GetName() const override { return ibT("form_attribute"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("making '%s' the main attribute of '%s'"),
			ArgAttribute().Text(params), ibMcpNameOf(params, ArgForm().Name()));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Say which attribute the form is ABOUT - its MAIN one, the head of every "
			"binding and the source its controls render against. form_get lists the "
			"attributes and marks the current main; this is what moves it. `main: false` on "
			"the current one clears it.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgAttribute(), ArgMain(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibValueMetaObjectFormBase* creator = nullptr;
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal, nullptr, &creator);
		if (form == nullptr)
			return false;

		ibFormAttributeValue* entry = AttributeNamed(form, ArgAttribute().Text(params), refusal);
		if (entry == nullptr)
			return false;

		// The panel's own verb: set it, or clear it when this one is already the main.
		const bool wanted = !ArgMain().Given(params) || ArgMain().Flag(params);
		form->SetMainAttribute(wanted ? entry : nullptr);

		if (!StoreForm(creator, form, result, refusal, ibMcpText("The main attribute was set")))
			return false;

		creator->GetMetaData()->Modify(true);

		// ⭐ ANSWERED WITH WHAT THE FORM HOLDS NOW, read back rather than echoed: a caller learns
		// what IS, and a form left with no main says so by naming nothing.
		const ibFormAttributeValue* now = form->GetMainAttribute();

		result.SetValue(ibT("form"), form->GetControlName());
		result.SetValue(ibT("main"), now != nullptr ? now->GetName() : ibString());

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormAttribute);

//---------------------------------------------------------------------------
// form_source
//---------------------------------------------------------------------------
//
// ⭐ WHAT A CONTROL CAN BE BOUND TO — asked of the SOURCE, which is the only
// thing that knows.
//
// A form is bound to a source object, and that source publishes what it offers
// through its explorer: every field with its name, its human title, its type, and
// whether it is a TABULAR SECTION — which is not a field but a source of its own,
// with columns underneath it. That is why the answer is a tree and not a list: a
// tablebox binds to the section, and each of its columns binds to a column of
// that section.
//
// Nothing here decides what is bindable. The explorer is what the form editor's
// own binding drop-down is built from, so a field that becomes available tomorrow
// is offered here the day it appears.
//
// ⚠ READ ONCE, WALKED FROM THE COPY. Re-materialising a source RESETS the helper
// vector these nodes live in, so a walk that outlives the call would dangle. This
// answers into a node and lets go.
//
class ibMcpToolFormSource : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_source"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("looking at what the form '%s' can bind to"),
			ibMcpNameOf(params, ArgForm().Name()));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("What the form's source offers to bind a control to: every field with its "
			"name, its title and its type, and every TABULAR SECTION with the columns under "
			"it. A field marked `unfolds` opens one more level - a section's columns, or the fields "
			"of what a reference points at, and their references in turn: the tree goes as deep as "
			"`path` is written. Ask this before form_bind - a name that is not here is a name "
			"the form cannot reach.\n"
			"A SECTION ALSO OFFERS ITS TOTALS: `Total<Column>` beside the columns, one per numeric column "
			"but the row number, the sum over its rows - read-only, kept right as rows change, nothing to compute. A "
			"field shows it under the table ('Object.Goods.TotalAmount'), and any table shows it as a "
			"column of one value.\n"
			"A PATH MAY OPEN WITH A TABLE ON THE FORM (form_get names it) - a table is a source too: "
			"its `CurrentRow` unfolds into the columns of the row the cursor stands on ('Goods.CurrentRow'), "
			"and a field bound to one ('Goods.CurrentRow.Item') follows the cursor, read-only. A table "
			"named like the section it shows is the TABLE in a path; the section is then reached from the "
			"main attribute by name ('Object.Goods').");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgPath(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal);
		if (form == nullptr)
			return false;

		// FROM A HOLDER — the main attribute, unless the path opens with another's name or a table's (PathHead).
		ibString path;
		bool named = false;
		const ibBackendSourceHolder* head = PathHead(form, ArgPath().Text(params), path, named);
		const ibSourceDataObject* source = head != nullptr ? head->GetSourceValue() : nullptr;

		if (source == nullptr) {
			// NOTHING TO UNFOLD is a state rather than a fault: a shared form has no main attribute, and an
			// attribute of a primitive type is a leaf a control binds to as it is.
			result.SetValue(ibT("note"), named
				? ibString::Format(ibMcpText("'%s' holds nothing to unfold - a control binds to it as it is."), head->GetName())
				: ibString(ibMcpText("This form has no main attribute - start `path` with one of its attributes "
					"(form_get lists them).")));
			result.AddField(ibT("fields"), ibDataValue::Array(std::vector<ibDataValue>()));
			return true;
		}

		// ⭐ THE SOURCE'S OWN WALK, by name — the one a script's `Control.Source = "…"` and form_bind take
		// (ibSourceDataObject::WalkColumns): a section's columns, across a REFERENCE the fields of what it points at,
		// as deep as the path is written and no deeper (stepping in eagerly is what makes the tree infinite). A name
		// that is not there raises with what that level offers — said back as the refusal.
		//
		// 🛑 IT WAS WALKED HERE TOO, a third copy beside the engine's two, stepping across a reference through an
		// empty reference built from the ACTIVE application rather than through the object the walk stood on.
		const ibString walked = !named ? path
			: path.IsEmpty() ? head->GetName() : head->GetName() + ibT(".") + path;
		ibSourceDescription hops;
		std::vector<ibValue> held;   // what the walk stepped into, alive while its level is read
		const ibSourceExplorer* explorer = nullptr;
		try {
			explorer = source->WalkColumns(path, named ? head->GetName() : ibString(), hops, held);
		}
		catch (const ibBackendInterruptException&) {
			throw;
		}
		catch (const ibCoreException& thrown) {
			refusal = thrown.GetErrorDescription();
			return false;
		}

		// THE LEVEL IS NAMED AS IT WAS WRITTEN — the field the path ends on; what that field is (a section, a
		// reference and to what) the level above already said in its type.
		result.SetValue(ibT("source"), !walked.IsEmpty() ? walked.AfterLast(ibT('.'))
			: explorer != nullptr ? explorer->GetSourceName() : ibString());
		if (!walked.IsEmpty())
			result.SetValue(ibT("path"), walked);

		const std::vector<ibDataValue> fields = explorer != nullptr ? Fields(explorer) : std::vector<ibDataValue>();
		result.AddField(ibT("fields"), ibDataValue::Array(fields));

		// A LEAF IS AN ANSWER TOO. A field with nothing under it is where a binding
		// ends; saying so saves a caller one more descent to find out.
		if (fields.empty())
			result.SetValue(ibT("note"),
				ibMcpText("Nothing unfolds from here - this is where a binding ends."));

		return true;
	}

private:

	// One level, and one only. Recursion here is what makes the tree infinite —
	// see the note at the `unfolds` flag.
	static std::vector<ibDataValue> Fields(const ibSourceExplorer* explorer)
	{
		std::vector<ibDataValue> out;

		for (unsigned int index = 0; index < explorer->GetHelperCount(); ++index) {

			const ibSourceExplorer* field = explorer->GetHelper(index);
			if (field == nullptr)
				continue;

			std::shared_ptr<ibDataNode> node = std::make_shared<ibDataNode>();

			// The NAME is what a binding writes; the SYNONYM is what a person reads
			// on the form. Both, and named apart — the same distinction a query field
			// keeps, and for the same reason.
			node->SetValue(ibT("name"), field->GetSourceName());

			// The id is what the BINDING is made of — a path is a chain of these,
			// and a name is how a person writes one down.
			node->AddField(ibT("id"), ibDataValue::Int((std::int64_t)field->GetSourceId()));

			const ibString synonym = field->GetSourceSynonym();
			if (!synonym.IsEmpty() && synonym != field->GetSourceName())
				node->SetValue(ibT("title"), synonym);

			if (!field->GetSourceGroup().IsEmpty())
				node->SetValue(ibT("group"), field->GetSourceGroup());

			// A SECTION IS NOT A FIELD. It is a source of its own, and a control
			// bound to it is a table rather than a box.
			if (field->IsTableSection())
				node->AddField(ibT("tabularSection"), ibDataValue::Bool(true));

			// ⭐⭐ LAZY, AND NOT AS AN OPTIMISATION. Unfolding eagerly walks into a
			// tabular section and then, at a REFERENCE, into the object it points
			// at — which has references of its own, and so on until the stack ends.
			// A source tree has no natural bottom; it has a bottom only relative to
			// the question being asked.
			//
			// So one level is answered, each node says whether there is more under
			// it, and the caller descends by naming the next segment in `path` —
			// which is exactly what a binding IS: a hop at a time.
			// A reference is told from its CLASS ID, which carries the kind in its
			// high byte — no metadata lookup, and no list of reference types kept
			// by hand.
			const bool unfolds = field->IsTableSection()
				|| field->GetHelperCount() > 0
				|| field->GetTypeDesc().ContainKind(ibClassKind_Reference);

			if (unfolds)
				node->AddField(ibT("unfolds"), ibDataValue::Bool(true));

			out.push_back(ibDataValue::Child(node));
		}

		return out;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormSource);

//---------------------------------------------------------------------------
// form_bind
//---------------------------------------------------------------------------
//
// ⭐ A BINDING IS A PATH, NOT A NAME, which is why it needs a verb of its own.
//
// form_set refused it and said so exactly: "wrong value kind (expected 5, got
// 4)" — the property holds a STRUCTURE, and a dotted string is a string. What it
// holds is a chain of HOPS, one per step: the field on the source, then a column
// of the section it named, or a field of the object a reference pointed at.
// Precisely what form_source unfolds, one level at a time.
//
// So this takes the path in the words a person writes it in and resolves it the
// way the form will read it — segment by segment, through the same explorer, and
// through metadata when a segment steps across a reference. A segment that does
// not resolve is refused WITH what that level offers, because the caller's next
// move is to pick one of them.
//
// SAME REASON metadata_set_type EXISTS BESIDE metadata_set: the commonest edit
// whose value is a structure gets a door where the structure can be said in
// words, instead of a general door where it cannot be said at all.
//
class ibMcpToolFormBind : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_bind"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("binding a control of '%s' to %s"),
			ibMcpNameOf(params, ArgForm().Name()),
			ArgPath().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Bind a control to what the form's source offers, by the dotted path "
			"form_source unfolds - 'Warehouse.Code' reaches through the reference into the "
			"catalog it points at, 'Products.Quantity' a column of a tabular section, and the path "
			"goes on through every reference it meets: 'Products.Product.Supplier.TaxNumber'. A field "
			"of what a row points at is a column like any other - 'List.Counterparty.TaxNumber' on a "
			"dynamic list's table needs no change to its query. A "
			"binding is a chain of hops, so it cannot be set as plain text through form_set. A path opened "
			"with another ATTRIBUTE's name starts there ('List.Price' - a column of a table showing a dynamic "
			"list); that name alone binds the control to the attribute itself - a Table to a dynamic list or "
			"a value table, a Spreadsheet to a data composition.\n"
			"A section's TOTAL is a field of the section ('Object.Goods.TotalAmount'): a field under the "
			"table, or a column of any table, showing one value. A path opened with a TABLE's name - the "
			"control's, as form_get lists it, not its attribute's - walks its current row "
			"('Goods.CurrentRow.Item'; on a list form 'DynamicList.CurrentRow.Company'): the field follows the "
			"cursor. A table named like its section is the table here - write 'Object.Goods...' for the section. "
			"What only opens - a table, a current row, a section - is no control's value but a table's: the path "
			"names one of its fields, or the binding is refused.\n"
			"`bar` and `entry` instead of `control` bind a command of a COMMAND BAR (its BoundCommand) as a "
			"Button's Command is bound: `path` the command as the studio's picker offers it.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgControl(), ArgPath(), ArgPropertyToBind(),
			ArgBar(), ArgEntry(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		ibValueMetaObjectFormBase* creator = nullptr;
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal, nullptr, &creator);
		if (form == nullptr)
			return false;

		// ⭐ A COMMAND OF A COMMAND BAR — the same command branch a button takes, its receiver the entry itself.
		if (ArgBar().Given(params))
			return BindEntry(creator, form, params, result, refusal);

		// ⚠ "NO CONTROL WITH THAT ID" IS THE WRONG SENTENCE WHEN NO ID CAME. It says the form was
		// searched and answers about a control the caller never named — so the caller goes looking
		// for a control that is missing, when what is missing is their own argument (2026-09-01).
		const ibFormId wanted = ArgControl().Whole(params);

		if (!ArgControl().Given(params)) {
			refusal = ibMcpText("Which control? form_bind needs the control's id - form_get lists them.");
			return false;
		}

		ibValueFrame* control = form->FindControlById(wanted);
		if (control == nullptr) {
			refusal = ibString::Format(
				ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(wanted.GetValue()));
			return false;
		}

		ibProperty* const binding = BindingNamed(control, ArgPropertyToBind().Text(params), refusal);
		if (binding == nullptr || !SetBinding(binding, ArgPath().Text(params), refusal)
			|| !StoreBinding(creator, form, binding, result, refusal))
			return false;

		SayControl(control, result);
		return true;
	}

private:

	// The binding placed and the form stored — said back twice, for a field's and a command's alike: the path as a PERSON
	// reads it, the text a script gets, and beside it the binding as the file holds it, hop count and all.
	static bool StoreBinding(ibValueMetaObjectFormBase* creator, ibValueForm* form, const ibProperty* binding,
		ibDataNode& result, ibString& refusal)
	{
		if (!StoreForm(creator, form, result, refusal, ibMcpText("The binding was set")))
			return false;

		creator->GetMetaData()->Modify(true);

		ibValue path;
		binding->GetDataValue(path);
		result.AddField(ibT("bound"), ibDataValue::Bool(!binding->IsEmptyProperty()));
		result.SetValue(ibT("property"), binding->GetName());
		result.SetValue(ibT("path"), path.GetString());
		result.AddField(ibT("binding"), binding->GetNodeValue());
		return true;
	}

	// …a command of a command bar, bound as form_add binds one — a submenu runs nothing.
	static bool BindEntry(ibValueMetaObjectFormBase* creator, ibValueForm* form, const ibDataNode& params,
		ibDataNode& result, ibString& refusal)
	{
		ibValueCommandBar* const bar = BarNamed(form, ArgBar().Whole(params), refusal);
		if (bar == nullptr)
			return false;
		if (!ArgEntry().Given(params)) {
			refusal = ibMcpText("Which entry? Name the command of the bar to bind as `entry` (form_control with `bar` "
				"lists them).");
			return false;
		}
		ibValueLayerObject* const entry = EntryNamed(bar, ArgEntry().Text(params), refusal);
		if (entry == nullptr)
			return false;
		if (entry->IsLayerContainer()) {
			refusal = ibString::Format(ibMcpText("'%s' is a submenu - it runs nothing; bind the commands under it."),
				entry->GetName());
			return false;
		}
		ibProperty* const binding = entry->GetProperty(ibT("BoundCommand"));
		if (!SetBinding(binding, ArgPath().Text(params), refusal) || !StoreBinding(creator, form, binding, result, refusal))
			return false;

		result.SetValue(ibT("bar"), bar->GetOwnerFrame()->GetControlName());
		result.SetValue(ibT("entry"), entry->GetName());
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormBind);

//---------------------------------------------------------------------------
// form_copy / form_paste
//---------------------------------------------------------------------------
//
// ⭐ THE STUDIO'S OWN COPY AND PASTE. The copy is the node as the form holds
// the control (SaveNode), the item it sits in with it — what the form editor
// puts on the client's board; the paste is the form's (ibValueForm::PasteObject),
// the one the editor's Paste takes. The clipboard knows which family it is
// holding and refuses the crossing.
//
// ⭐ AND NOT THROUGH THE OS CLIPBOARD: that board belongs to the person at the
// keyboard, a tool writing to it would overwrite what they had just copied, and
// reaching it needs a lock a window may be holding. The payload is the same
// node; only the pocket differs.
//
// A control copies its whole subtree, so copying a group copies what is in it.
//

class ibMcpToolFormCopy : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_copy"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("copying a form control");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Copy a control - and everything inside it - into the caller's own buffer, to "
			"be pasted into this form or another one. The copy carries every property the "
			"control has, including its binding, which is why copying a laid-out field is a "
			"truer way to make the next one than adding a bare control and setting what you "
			"remember to set.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgControl(), ArgSlot(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal);
		if (form == nullptr)
			return false;

		const ibFormId wanted = ArgControl().Whole(params);

		ibValueFrame* control = form->FindControlById(wanted);
		if (control == nullptr) {
			refusal = ibString::Format(
				ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(wanted.GetValue()));
			return false;
		}

		// THE FORM IS NOT A CONTROL YOU CAN PASTE. It is the frame everything else
		// lives in, and the studio's own copy refuses it for the same reason.
		if (control->GetComponentType() == COMPONENT_TYPE_FRAME) {
			refusal = ibMcpText("The form itself is not a control. Copy the form metaobject with "
				"metadata_copy instead.");
			return false;
		}

		// How it sits in its sizer goes with it — its own node holds it (ibValueFrame::GetSizerItem).
		ibDataNode copied(control->GetClassType(), control->GetControlId());

		if (!control->SaveNode(copied)) {
			refusal = ibString::Format(ibMcpText("'%s' could not be copied."),
				control->GetControlName());
			return false;
		}

		const ibString slotName = ArgSlot().Text(params);

		ibMcpClipboardSlot& slot = ibMcpClipboard(slotName);

		slot.m_kind = ibMcpClipboardKind::Control;
		slot.m_name = control->GetControlName();
		slot.m_what = control->GetClassName();
		slot.m_payload = copied;

		result.SetValue(ibT("slot"), slotName.IsEmpty() ? ibString(ibT("default")) : slotName);
		result.SetValue(ibT("name"), slot.m_name);
		result.SetValue(ibT("class"), slot.m_what);

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormCopy);

class ibMcpToolFormPaste : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_paste"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibMcpText("pasting a form control");
	}

	ibString GetDescription() const override
	{
		return ibMcpText("Paste what form_copy put in the buffer, into a form - the same one or a "
			"different one. The control that arrives is a new one with a name of its own.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgParent(), ArgName(), ArgSlot(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const ibString slotName = ArgSlot().Text(params);

		ibMcpClipboardSlot& slot = ibMcpClipboard(slotName);

		if (slot.IsEmpty()) {
			refusal = ibMcpText("Nothing has been copied. Call form_copy first.");
			return false;
		}

		if (slot.m_kind != ibMcpClipboardKind::Control) {
			refusal = ibString::Format(
				ibMcpText("The buffer holds %s, not a form control."),
				ibMcpClipboardKindName(slot.m_kind));
			return false;
		}

		ibValueMetaObjectFormBase* creator = nullptr;
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal, nullptr, &creator);
		if (form == nullptr)
			return false;

		ibValueFrame* parent = form;
		const ibFormId into = ArgParent().Whole(params);
		if (into.IsOk()) {
			parent = form->FindControlById(into);
			if (parent == nullptr) {
				refusal = ibString::Format(
					ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(into.GetValue()));
				return false;
			}
		}

		// THE STUDIO'S PASTE — the form puts it: in `parent`, else in the first of its parents that takes one of its
		// class, under this form's ids, its names unique on it. Nothing here has to know what was copied.
		ibValueFrame* const pasted = form->PasteObject(parent, slot.m_payload);

		if (pasted == nullptr) {
			refusal = ibString::Format(
				ibMcpText("A %s cannot go there. form_get shows what each control already holds."),
				slot.m_what);
			return false;
		}

		const ibString name = ArgName().Text(params);
		if (!name.IsEmpty())
			pasted->SetControlName(name);

		// ⚠ SAVED, OR IT NEVER HAPPENED — the application keeps the layout, and
		// the value form is ours only for the length of this call.
		if (!StoreForm(creator, form, result, refusal, ibMcpText("The control was pasted")))
			return false;

		creator->GetMetaData()->Modify(true);

		result.AddField(ibT("controlId"), ibDataValue::Int(pasted->GetControlId()));
		result.SetValue(ibT("class"), pasted->GetClassName());
		result.SetValue(ibT("name"), pasted->GetControlName());
		result.SetValue(ibT("copiedFrom"), slot.m_name);

		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormPaste);

//---------------------------------------------------------------------------
// form_accepts
//---------------------------------------------------------------------------
//
// ⭐⭐ WHAT A CONTROL OF THIS CLASS WOULD HOLD — asked by building one where it would live, and
// taking it straight back out. The twin of metadata_accepts, and it exists for the same reason: a
// caller had to ADD a Field before it could learn what a Field has, so learning cost an edit.
//
// ⭐ AND THE SAME TREE RULE, because a form has one too. Max, 2026-09-01: *"with controls it will be
// the same trouble"* — a control is never born loose; `CreateControl(class, parent)` takes the
// parent it goes under, and the form itself is the parent when none is named. So the question is
// asked WHERE the control would stand: what a Layout accepts inside a page is not what it accepts
// at the top of a form, and a class the parent will not take is an answer, not a failure.
//
// Nothing is left behind: RemoveControl is the door form_remove uses, and the form is not saved.
class ibMcpToolFormAccepts : public ibMcpTool {
public:

	ibString GetName() const override { return ibT("form_accepts"); }

	ibString GetActivity(const ibDataNode& params) const override
	{
		return ibString::Format(ibMcpText("asking what a %s holds"), ArgClass().Text(params));
	}

	ibString GetDescription() const override
	{
		return ibMcpText("What a control of this class holds - every property with what it takes, and the "
			"events it can be given handlers for - WITHOUT adding one. An empty one is built where "
			"it would live, asked, and dropped. Name `parent` to ask about it inside a particular "
			"container: a form is a tree, and what a class may hold depends on where it stands.");
	}

	const std::vector<ibMcpArgument>& Arguments() const override
	{
		static const std::vector<ibMcpArgument> s_arguments = { ArgForm(), ArgClass(), ArgParent(), ibMcpMetaDataArgument() };
		return s_arguments;
	}

	bool Call(const ibDataNode& params, ibDataNode& result, ibString& refusal) const override
	{
		const ibValuePtr<ibValueForm> form = OpenForm(params, refusal);
		if (form == nullptr)
			return false;

		ibValueFrame* parent = form;
		const ibFormId into = ArgParent().Whole(params);

		if (into.IsOk()) {
			parent = form->FindControlById(into);
			if (parent == nullptr) {
				refusal = ibString::Format(
					ibMcpText("This form has no control with id %lld. form_get lists them."), static_cast<long long>(into.GetValue()));
				return false;
			}
		}

		const ibString className = ArgClass().Text(params);
		ibValueFrame* sample = form->CreateControl(className, parent);

		// ⭐ A REFUSAL THAT NAMES THE PLACE. "Cannot be created" on its own reads as a broken class
		// name; the parent is half the answer, and a caller that hears which container turned it
		// down knows to ask about another one.
		if (sample == nullptr) {
			refusal = ibString::Format(
				ibMcpText("A '%s' cannot stand inside '%s'. A form is a tree - name a different `parent`, "
				  "or form_control on an existing control shows what its container takes."),
				className, parent == form ? ibMcpText("the form") : parent->GetControlName());
			return false;
		}

		SayControl(sample, result);
		ibMcpSayProperties(sample, result);

		// THE EVENTS TOO — a control's handlers are half of what it can be told to do, and they are
		// asked of the control exactly as the properties are.
		std::vector<ibDataValue> events;
		for (unsigned int index = 0; index < sample->GetEventCount(); ++index) {

			ibEvent* event = sample->GetEvent(index);
			if (event == nullptr)
				continue;

			std::shared_ptr<ibDataNode> entry = std::make_shared<ibDataNode>();
			entry->SetValue(ibT("name"), event->GetName());

			std::vector<ibDataValue> arguments;
			for (const ibString& argument : event->GetArgs())
				arguments.push_back(ibDataValue::String(argument));
			entry->AddField(ibT("arguments"), ibDataValue::Array(arguments));

			events.push_back(ibDataValue::Child(entry));
		}
		result.AddField(ibT("events"), ibDataValue::Array(events));

		// TAKEN BACK OUT, the way form_remove takes one out. The form was never saved, so the
		// application is as it was.
		form->RemoveControl(sample);
		return true;
	}
};

MCP_TOOL_REGISTER_STUDIO(ibMcpToolFormAccepts);

//---------------------------------------------------------------------------
// what a FORM can be half-built into — app_check asks this too
//---------------------------------------------------------------------------
//
// ⭐⭐ A COMPOSITION DOES NOT ONLY LIVE IN THE METADATA. It lives on FORMS as well — a list, a
// composer dropped onto a gridbox, a table — and anything on a form can hold one (Max, 2026-09-02:
// *"a composer can be on a form too, like a list"*, *"anything can live there — tables, a composer,
// a list"*). The application-wide check walks metaobjects, and metaobjects are exactly where
// these are NOT: a form keeps its controls as a blob, which is unreadable to anything that cannot
// build them.
//
// 🛑 SO WITHOUT THIS THE AUDIT WOULD ANSWER "nothing half-built" ABOUT A BASE WITH AN EMPTY LIST ON
// EVERY SCREEN — and a false clean is acted on, while a missing check is not. It registers itself
// through the audit registry (mcpTool.h), so the answer grows by LINKING the DLL that knows about
// forms rather than by the backend learning what a control is.
//
// ⚠ NOTHING IS RUN. The form is loaded from its stored blob — LoadForm builds the control tree and
// nothing else — so no module fires, no source is bound and no window appears. A check with side
// effects is one nobody dares call twice.
class ibMcpAuditForms : public ibMcpAudit {

	// ⭐ ASKED OF THE PROPERTY, NOT OF THE CONTROL. Which controls may carry a composition is a
	// list that goes stale the day somebody adds one; a property that STORES a composition is what
	// it is, whatever holds it. So every property of every control is asked, and the ones that
	// answer are the ones that matter.
	//
	// AND THE TWO KINDS ARE JUDGED DIFFERENTLY. A report composition owes outputs and selected
	// fields; a LIST is a degenerate composer and owes neither — demanding an output of it would
	// report every list in the application as broken, which is how an audit teaches people to
	// ignore it.
	// ⭐ THE COMPOSITION A PROPERTY CARRIES, ASKED ONCE — and with it the second fact the caller
	// needs: which rules to judge it by. Two classes on a control carry one: a report's composition,
	// and a dynamic list judged as a list.
	//
	// 🛑 IT WAS THREE CASTS IN A ROW AT THE CALLSITE, which is the same question asked three times
	// and answered in three places. Each cast BINDS its name and is used inside its own branch —
	// that part was right — but the chain itself belongs behind one door: the fourth class to carry
	// a composition will be added to this function, and every caller has it at once.
	static const ibCompositionDescription* CompositionIn(const ibProperty* property, bool& asReport)
	{
		if (const ibPropertyDataComposition* asData =
				dynamic_cast<const ibPropertyDataComposition*>(property)) {
			asReport = true;
			return &asData->GetValueAsCompositionDesc();
		}

		// A LIST IS NOT A REPORT, and the difference is not cosmetic: a list needs no output and no
		// variant, so judging it by a report's rules complains about everything it correctly lacks.
		if (const ibPropertyDynamicList* asList =
				dynamic_cast<const ibPropertyDynamicList*>(property)) {
			asReport = false;
			return &asList->GetValueAsCompositionDesc();
		}

		return nullptr;
	}

	static void CheckControl(ibPropertyObject* holder, const ibValueMetaObject* about,
		const ibComplain& complain)
	{
		if (holder == nullptr)
			return;

		for (unsigned int index = 0; index < holder->GetPropertyCount(); index++) {

			ibProperty* property = holder->GetProperty(index);
			if (property == nullptr)
				continue;

			bool asReport = true;
			const ibCompositionDescription* composition = CompositionIn(property, asReport);

			if (composition == nullptr)
				continue;

			if (composition->m_query.IsEmpty()) {
				complain(about, ibString::Format(
					ibMcpText("'%s' reads nothing - its composition has no query, so the control is empty "
					  "whatever the person does"), property->GetName()));
				continue;
			}

			if (!asReport)
				continue;

			std::vector<ibString> missing;
			ibMcpComposerComplaints(*composition, missing);

			for (const ibString& one : missing)
				complain(about, ibString::Format(ibMcpText("'%s': %s"), property->GetName(), one));
		}
	}

public:

	void Check(ibMetaData* metaData, const ibComplain& complain) const override
	{
		if (metaData == nullptr || !metaData->IsOpen())
			return;

		for (ibValueMetaObject* object : metaData->GetAnyArrayObject<ibValueMetaObject>(true)) {

			ibValueMetaObjectFormBase* creator =
				object != nullptr ? object->ConvertToType<ibValueMetaObjectFormBase>() : nullptr;

			if (creator == nullptr)
				continue;

			// AN EMPTY BLOB IS A GENERATED FORM — the platform lays it out when it is opened, and
			// there is nothing stored to find fault with. Not a complaint: it is how most forms in
			// a young application legitimately are.
			const ibMemoryBuffer data = creator->GetFormData();
			if (data.GetDataLen() == 0)
				continue;

			ibValueForm form(ibFormRequest(), creator);
			if (!form.LoadForm(data))
				continue;

			for (ibValueControl* control : form.GetControlList())
				CheckControl(control, object, complain);
		}
	}
};

MCP_AUDIT_REGISTER(ibMcpAuditForms);
