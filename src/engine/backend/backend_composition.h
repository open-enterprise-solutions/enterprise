#ifndef __BACKEND_COMPOSITION_H__
#define __BACKEND_COMPOSITION_H__

// ⭐⭐ WHAT THIS SIDE RESTORES FROM A COMPOSITION. The description (core/description/compositionDescription.h)
// keeps every value PACKED — a filter's literal, a parameter's, an appearance's — and stores nothing else: no
// runtime value, no application, no check. The runtime restores what it runs from it, here, against the
// application it runs in (Max, 2026-10-12: "the schema keeps the values serialised; the runtime restores
// them from the schema").
#include "backend/backend_core.h"
#include "backend/compiler/value.h"
#include "core/description/compositionDescription.h"
#include "core/description/templateDescription.h"

// ⭐ THE TWO DOORS BETWEEN A STORE AND A RUNTIME VALUE — the only places where one becomes the other.
// Reading needs the application the value is read against (references and enum members are built
// by the metadata, not by the value factory); writing needs nothing, a value packs itself.
BACKEND_API ibValue    ibStoredValue(const ibDataNode& stored, const class ibMetaData* metaData);
BACKEND_API void       ibStoreValue(ibDataNode& stored, const ibValue& value);
BACKEND_API ibDataNode ibStoreValue(const ibValue& value);   // …the node itself, for a line built in one go

// ⭐ THE READ ON THIS SIDE, AGAINST THE APPLICATION IT BELONGS TO. The core one keeps every value packed and
// asks nothing; this one reads each of them back once, so a value this application cannot build (a type it no
// longer has) refuses the read here rather than the run later. No application — the core read alone.
class BACKEND_API ibBackendSettingsDescriptionMemory : public ibSettingsDescriptionMemory {
public:
	static bool ReadNode(const ibDataNode& node, ibSettingsDescription& settings, const class ibMetaData* metaData = nullptr);
};

class BACKEND_API ibBackendCompositionDescriptionMemory : public ibCompositionDescriptionMemory {
public:
	static bool ReadNode(const class ibDataValue& value, ibCompositionDescription& composition, const class ibMetaData* metaData = nullptr);
	static bool ReadNode(const ibDataNode& node, ibCompositionDescription& composition, const class ibMetaData* metaData = nullptr);
};

// …and a template's, whose composition — when it holds one — is read the same way.
class BACKEND_API ibBackendTemplateDescriptionMemory : public ibTemplateDescriptionMemory {
public:
	static bool ReadNode(const class ibDataValue& value, ibTemplateDescription& templateDesc, const class ibMetaData* metaData = nullptr);
};

// ⭐ A COMPOSITION AS THE TEXT A FILE KEEPS (ibFileKind::Composition) — what JSONString writes of a CompositionSchema — and such a text
// read: one that holds none is refused, in words for the person whose file it is.
BACKEND_API ibString ibWriteCompositionText(const ibCompositionDescription& composition, const class ibMetaData* metaData);
BACKEND_API ibCompositionDescription ibReadCompositionText(const ibString& text);

// ⭐ WHAT A PERSON READS OF A VARIANT — the synonym IN THE APPLICATION'S LANGUAGE, else the name. The synonym
// is written down as a translated text (`en = '…'; ru = '…'; uk = '…';`), which is a FORM of storage and not a
// caption: handed straight to a menu it put that whole line in front of the reader (2026-09-16). Every reader of
// a variant's caption asks here, so the language is decided in one place - and the two localizations stay apart:
// the buttons around it are the PLATFORM's, this text is the APPLICATION's and comes from the application.
BACKEND_API ibString ibVariantCaption(const ibVariantDescription& variant);

// ⭐ SETTINGS THAT CANNOT BE APPLIED ARE REFUSED, not silently dropped. A condition with no field,
// or a value whose type the field cannot hold, would either narrow the list by nothing or make the
// query lie — so this RAISES (ibBackendRuntimeException) rather than answering false.
//
// ONE CHECK, TWO FACES: the runtime gets an exception it can catch; a settings window catches the
// same one and shows the message as a warning instead of closing. Nothing is validated twice.
BACKEND_API void ibValidateSettings(const ibSettingsDescription& settings);

#endif
