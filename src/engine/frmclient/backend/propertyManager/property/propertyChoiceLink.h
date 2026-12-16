#ifndef __PROPERTY_CHOICE_LINK_H__
#define __PROPERTY_CHOICE_LINK_H__

#include "frmclient/backend/propertyManager/propertyObject.h"   // ibPropertyChoiceList
#include "core/description/sourceDescription.h"                  // ibSourceDescription — the path a source is stored by

// THE DESKTOP'S HEADER OF THE TWO CHOICE PROPERTIES (backend/propertyManager/property/propertyChoiceLink.h), down to the
// one question their windows ask outside them. The properties themselves are the server's: on the client a row is one
// class (ibPropertySerializable), and what the desktop's ibPropertyChoiceLink::GetValueList offers — the fields that
// may govern this one — comes as that row's choices.
//
// ⭐ THE REFERENCE TYPES OF A FIELD, AS ITS ROW BRINGS THEM. They are read off the field's type description and the
// application, on the server, which writes them on the row of a link by type and of the choice parameters
// (ibPropertyInspector — the row's Targets). A row that brings none (an older server) answers none: the link's
// window then asks no question of which type a link decides, and the parameters' window has no target.
//
// ⚠ ASKED OF THE PROPERTY, NOT OF ITS OWNER: the owner holds no application here, the row holds the answer.
FRMCLIENT_API void ibFieldReferenceTypes(const ibBackendProperty* property, ibPropertyChoiceList& list);

// The class a reference type is registered under — what a link keeps (the desktop's
// ibMetaData::GetIdObjectFromMetaId) — by the type's metaobject, its application's metaId (core/appMetaId.h); none: 0.
FRMCLIENT_API ibClassId ibFieldReferenceClass(const ibBackendProperty* property, const ibAppMetaId& type);

// The fields of one target type a parameter may fill (the desktop's ibPropertyChoiceParameterLinks::GetParameterList),
// by the type's metaobject; and the fields beside this one that may supply a value (…::GetSourceList).
FRMCLIENT_API void ibChoiceParameterList(const ibBackendProperty* property, const ibAppMetaId& type, ibPropertyChoiceList& list);
// …and the type a choice parameter naming one of them holds its fixed value in (#773), as the server writes it on the field
// (the desktop's ibPropertyChoiceParameters::GetProtocolValue). False: no fixed value is held for that parameter's type, or
// the row comes from an older server. With it the values that type lists, each with the word the server names it by (the
// switch's Values): what a row's cell offers, and how it names the one a row holds. `empty` — the type's empty value as the
// server wrote it (its EmptyValue, a reference's, which says itself only so), else the one the client makes.
FRMCLIENT_API bool ibChoiceParameterType(const ibBackendProperty* property, const ibAppMetaId& type, const ibAppMetaId& parameter,
	struct ibTypeDescription& typeDesc, std::vector<ibValue>& values, wxArrayString& captions, ibValue& empty);
FRMCLIENT_API void ibChoiceSourceList(const ibBackendProperty* property, ibPropertyChoiceList& list);
// …and the path one of them stores, by its Id in that list — the hops a row or a link names it by: one for a neighbour of
// an attribute, through the dot for what a control reaches (#616). The Id only says which row it is.
FRMCLIENT_API ibSourceDescription ibChoiceSourcePath(const ibBackendProperty* property, const std::int64_t& sourceId);

// Whether the row brought the lists the parameters' window is built of — the window is opened only then.
FRMCLIENT_API bool ibChoiceHasLists(const ibBackendProperty* property);

// THE PARAMETERS' WINDOW'S TWO QUESTIONS — the desktop's declarations, each a walk over the application from this
// field: what it stands in (the object or the tabular section whose other fields are its neighbours), and which fields
// of what it refers to an attribute could fill, the likeliest first, and the one that is obvious. The server answers
// both on the row (its Sources — ibPropertyInspector), so they are asked of the property; a row without them answers
// none: no holder named, nothing an attribute fills. A source by its Id in the list; what it fills by the parameter's
// application's metaId, as a row holds it.
FRMCLIENT_API ibString ibChoiceHolderName(const ibBackendProperty* property);
FRMCLIENT_API void ibChoiceParametersForSource(const ibBackendProperty* property, const std::int64_t& sourceId,
	std::vector<ibAppMetaId>& out, ibAppMetaId* obvious = nullptr);

#endif
