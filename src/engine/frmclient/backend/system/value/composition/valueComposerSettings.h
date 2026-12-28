#ifndef __VALUE_COMPOSER_SETTINGS_H__
#define __VALUE_COMPOSER_SETTINGS_H__

// ---------------------------------------------------------------------------
// THE COMPOSER'S SETTINGS AT RUNTIME — the live surface over a composition
// description, and the one place that surface is allowed to live.
//
// ⭐⭐ WHY THE FILE EXISTS BEFORE THE THING DOES (Max, 2026-08-23: "make a new
// class in composition, a blank — call it the composer's settings; that is where
// all the runtime lives").
//
// There WAS such a surface — ibValueListSettings and the Filter / Sort / Group
// value objects under it, in composition/listFilter.h. It went under the knife,
// deliberately and whole, because it had become a SECOND model of what a
// composition is: it kept its own storage, mirrored the description's parts
// without their arrays, and was wired to a composer that had a third copy of the
// same settings. Nothing read all three consistently, so a filter set one way was
// invisible the other.
//
// What is left is the single answer: the DESCRIPTION is the model
// (core/description/compositionDescription.h). Filters, sorts, groupings, resources,
// levels and variants are data with arrays that can be walked, copied, compared
// and written out. A window edits a COPY of it and puts the copy back on OK; the
// composer reads it to build the query.
//
// ⚠ SO THIS IS A HOME, NOT A HALF-BUILT TENANT. The runtime wrapper gets built
// over the settled structure, in an operation of its own — a container that
// borrows a description, unfolds its arrays into script-visible collections,
// lets a script add and remove lines, and tells its source to refresh. Until
// then nothing here pretends to be it: an object that half exists is exactly
// what was just removed.
//
// ⚠ AND IT IS ONE SURFACE FOR BOTH. A list and a report differ in what their
// description CONTAINS, never in what it is — so whatever grows here serves both,
// the way the description already does.

#include "frmclient/backend/compiler/enumUnit.h"        // ibValueEnumeration — a registered word IS a picker
#include "core/description/compositionDescription.h"   // the words themselves, and the data they describe
#include "frmclient/backend/system/value/composition/valueComposerField.h"   // the other half of the surface

// ============================ the pickers ==================================
//
// ⭐ A REGISTERED ENUMERATION IS THE EDITOR'S DROP-DOWN. A bare C++ enum is something no form can
// offer — which is exactly how a grouping's kind spent a long time being unchangeable. Registered,
// the same value becomes offerable, writable and script-visible at once.
//
// ⚠ THEY LIVE HERE, NOT WITH THE DESCRIPTION. A description holds no runtime at all — not even a
// value, which it keeps packed (backend_composition.h restores it). These are runtime — the first tenants of this file,
// and the part of the old wrapper that had to survive it, because a settings window without its
// drop-downs is a settings window nobody can use.

class FRMCLIENT_API ibValueEnumFilterGroupKind : public ibValueEnumeration<ibFilterGroupKind> {
public:
	ibValueEnumFilterGroupKind() : ibValueEnumeration() {}
	// The class the engine registers it by — what a member is written as (valueComposerSettings.cpp).
	virtual ibClassId GetClassType() const override { return enum_to_clsid("EN_FGRP"); }
	virtual void CreateEnumeration() override {
		// Captions are the OPERATOR alone — the choice opens on a group's operator cell, and it
		// must offer what it sets.
		AddEnumeration(ibFilterGroupKind_And, ibT("And"), _("And"));
		AddEnumeration(ibFilterGroupKind_Or,  ibT("Or"),  _("Or"));
		AddEnumeration(ibFilterGroupKind_Not, ibT("Not"), _("Not"));
	}
};

class FRMCLIENT_API ibValueEnumFilterDisplayMode : public ibValueEnumeration<ibFilterDisplayMode> {
public:
	ibValueEnumFilterDisplayMode() : ibValueEnumeration() {}
	virtual ibClassId GetClassType() const override { return enum_to_clsid("EN_FDSP"); }
	virtual void CreateEnumeration() override {
		AddEnumeration(ibFilterDisplayMode_Normal,       ibT("Normal"),       _("Normal"));
		AddEnumeration(ibFilterDisplayMode_QuickAccess,  ibT("QuickAccess"),  _("Quick access"));
		AddEnumeration(ibFilterDisplayMode_Inaccessible, ibT("Inaccessible"), _("Inaccessible"));
	}
};

// HOW A GROUPING UNFOLDS — the language's own three words, over the one enum every tier names
// (query/queryUnfold.h). There is no second vocabulary to keep in step, which is the point.
class FRMCLIENT_API ibValueEnumGroupKind : public ibValueEnumeration<ibQueryDimUnfold> {
public:
	ibValueEnumGroupKind() : ibValueEnumeration() {}
	virtual ibClassId GetClassType() const override { return enum_to_clsid("EN_GRPK"); }
	virtual void CreateEnumeration() override {
		AddEnumeration(ibQueryDimUnfold::Elements,      ibT("Elements"),      _("Elements"));
		AddEnumeration(ibQueryDimUnfold::Hierarchy,     ibT("Hierarchy"),     _("Elements and hierarchy"));
		AddEnumeration(ibQueryDimUnfold::HierarchyOnly, ibT("HierarchyOnly"), _("Hierarchy only"));
	}
};

class FRMCLIENT_API ibValueEnumComparisonKind : public ibValueEnumeration<ibComparisonKind> {
public:
	ibValueEnumComparisonKind() : ibValueEnumeration() {}
	virtual ibClassId GetClassType() const override { return enum_to_clsid("EN_CMPK"); }
	virtual void CreateEnumeration() override {
		AddEnumeration(ibComparisonKind_Equal,        ibT("Equal"),        _("Equal"));
		AddEnumeration(ibComparisonKind_NotEqual,     ibT("NotEqual"),     _("Not equal"));
		AddEnumeration(ibComparisonKind_Greater,      ibT("Greater"),      _("Greater"));
		AddEnumeration(ibComparisonKind_Less,         ibT("Less"),         _("Less"));
		AddEnumeration(ibComparisonKind_GreaterEqual, ibT("GreaterEqual"), _("Greater or equal"));
		AddEnumeration(ibComparisonKind_LessEqual,    ibT("LessEqual"),    _("Less or equal"));
		AddEnumeration(ibComparisonKind_Contains,     ibT("Contains"),     _("Contains"));
		// Naming a comparison here is what makes it offerable — the language could say both of
		// these long before a filter could.
		AddEnumeration(ibComparisonKind_In,                 ibT("In"),                 _("In list"));
		AddEnumeration(ibComparisonKind_NotIn,              ibT("NotIn"),              _("Not in list"));
		AddEnumeration(ibComparisonKind_InHierarchy,        ibT("InHierarchy"),        _("In group"));
		AddEnumeration(ibComparisonKind_NotInHierarchy,     ibT("NotInHierarchy"),     _("Not in group"));
		AddEnumeration(ibComparisonKind_InListHierarchy,    ibT("InListHierarchy"),    _("In group from list"));
		AddEnumeration(ibComparisonKind_NotInListHierarchy, ibT("NotInListHierarchy"), _("Not in group from list"));
		AddEnumeration(ibComparisonKind_Filled,       ibT("Filled"),       _("Filled"));
		AddEnumeration(ibComparisonKind_NotFilled,    ibT("NotFilled"),    _("Not filled"));
	}
};

class FRMCLIENT_API ibValueEnumSortDirection : public ibValueEnumeration<ibSortDirection> {
public:
	ibValueEnumSortDirection() : ibValueEnumeration() {}
	virtual ibClassId GetClassType() const override { return enum_to_clsid("EN_SDIR"); }
	virtual void CreateEnumeration() override {
		AddEnumeration(ibSortDirection_Ascending,  ibT("Ascending"),  _("Ascending"));
		AddEnumeration(ibSortDirection_Descending, ibT("Descending"), _("Descending"));
	}
};

#endif // __VALUE_COMPOSER_SETTINGS_H__
