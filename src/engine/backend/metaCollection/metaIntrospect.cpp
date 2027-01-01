////////////////////////////////////////////////////////////////////////////
//	Description : reading the shape of an application
////////////////////////////////////////////////////////////////////////////

#include "backend/metaCollection/metaIntrospect.h"

#include "core/memory/memoryStream.h"            // ibWriterMemory — the JSON sink
#include "backend/metaData.h"
#include "backend/metaCollection/metaObject.h"
#include "backend/metaCollection/metaObjectMetadata.h"   // GetCompileSyntax — the application's dialect
#include "backend/objCtor.h"                  // ibCtorMetaValueType — full type, for the type resolver
#include "core/serialize/provider/jsonProvider.h"

ibClassId ibResolveMetaKind(const ibMetaData* metaData, const ibString& kind)
{
	if (metaData == nullptr || !metaData->IsOpen())
		return 0;

	// THE ONE REGISTRY every metatype registers itself in
	// (METADATA_TYPE_REGISTER → ibValue::RegisterCtor). So "Catalog" here is the
	// same "Catalog" an application writes, by construction rather than by a
	// table somebody has to keep in step — and a metatype added tomorrow is
	// answerable the day it registers, with nothing edited here.
	const ibCtorAbstractType* ctor = ibValue::GetAvailableCtor(kind);
	if (ctor == nullptr)
		return 0;

	// Not everything with a name is a metatype: a value class and a control
	// register too, and asking for "Array" must not return every array.
	if (ctor->GetObjectTypeCtor() != ibCtorObjectType::ibCtorObjectType_object_metadata)
		return 0;

	return ctor->GetClassType();
}

std::vector<const ibValueMetaObject*> ibListMetaObjects(const ibMetaData* metaData, const ibString& kind)
{
	std::vector<const ibValueMetaObject*> objects;

	const ibClassId clsid = ibResolveMetaKind(metaData, kind);
	if (clsid == 0)
		return objects;

	for (const ibValueMetaObject* object : metaData->GetAnyArrayObject<ibValueMetaObject>(clsid))
		if (object != nullptr)
			objects.push_back(object);

	return objects;
}

std::vector<ibString> ibListMetaObjectNames(const ibMetaData* metaData, const ibString& kind)
{
	std::vector<ibString> names;

	for (const ibValueMetaObject* object : ibListMetaObjects(metaData, kind))
		names.push_back(object->GetName());

	return names;
}

ibValueMetaObject* ibFindMetaObject(ibMetaData* metaData, const ibString& kind, const ibString& name)
{
	const ibClassId clsid = ibResolveMetaKind(metaData, kind);
	if (clsid == 0)
		return nullptr;

	// ⭐ THE TREE FINDS ITS OWN. This used to pull every object of the kind and compare names in a
	// loop — a second copy of ibMetaData::FindAnyObjectByFilter, which takes the name and the clsid
	// together and is the one road the studio and the compiler already take.
	//
	// ⚠ AND THE CLSID IS NOT ONLY A FILTER. Given one, the walk settles the cast with a static_cast,
	// because an exact class id IS an exact type; without one it has to dynamic_cast every candidate.
	// Naming the kind therefore costs nothing and buys the cheap answer.
	//
	// ⭐ AND IT DESCENDS. Without the child filter the walk sees only what hangs off the top of the
	// application — so every NESTED kind was unfindable by name: a Template, a Form, a Composer, a
	// Command, an Attribute. Told *"created Template 'Template1'"*, nothing could then look it up,
	// and `metadata_get` answered "No Template is named 'Template1'" about one that plainly existed
	// (2026-09-01). The debugger's own lookup has always passed `true` here, for the same reason —
	// a module is nested too.
	return metaData->FindAnyObjectByFilter<ibValueMetaObject>(name, clsid, true);
}

ibValueMetaObject* ibFindMetaObject(ibMetaData* metaData, const ibString& fullName)
{
	// By its kind and name, then down: the child whose own full name is the one asked for, or begins it.
	const ibString rest = fullName.AfterFirst(ibT('.'));
	ibValueMetaObject* object = ibFindMetaObject(metaData, fullName.BeforeFirst(ibT('.')), rest.BeforeFirst(ibT('.')));
	while (object != nullptr && !stringUtils::IsSameAs(object->GetFullName(), fullName)) {
		ibValueMetaObject* below = nullptr;
		for (unsigned int at = 0; at < object->GetChildCount() && below == nullptr; ++at) {
			ibValueMetaObject* const child = object->GetChild(at);
			const ibString name = child->GetFullName();
			if (child->IsAllowed() && (stringUtils::IsSameAs(name, fullName) || stringUtils::IsSameAs(name + ibT("."), fullName.Left(name.length() + 1))))
				below = child;
		}
		object = below;
	}
	return object;
}

ibValueMetaObject* ibFindMetaObjectById(ibMetaData* metaData, const ibAppMetaId& id)
{
	if (metaData == nullptr || !metaData->IsOpen())
		return nullptr;

	// 🛑 THE ROOT IS PART OF THE TREE AND IS NOT ONE OF ITS CHILDREN. The walk below starts AT the
	// common object and descends, so the one object it can never return is the object it starts
	// from — and the application root is a metaobject like any other: it has a metaId, it is
	// selectable in the studio's tree, it carries help and notes, and the notes on it are where
	// the direction of the whole application belongs.
	//
	// Which meant every tool that addresses by id — read it, describe it, write a note on it —
	// silently could not reach the one object a caller is most likely to be told to write on.
	// Fixed HERE rather than in each of them: they all ask this one question. (A package's root the search finds itself,
	// by the package its id names.)
	if (ibValueMetaObject* const root = metaData->GetRootMetaObject(); root != nullptr && root->CompareId(id))
		return root;

	// use_child_filter — walk INTO the objects, not only across the top level:
	// an attribute and a tabular section have ids of their own, and a caller
	// holding one got it from an answer that described a whole object.
	return metaData->FindAnyObjectByFilter<ibValueMetaObject>(id, /*use_child_filter*/ true);
}

bool ibBuildMetaObjectNode(ibValueMetaObject* object, ibDataNode& node)
{
	if (object == nullptr)
		return false;

	// ⚠ DESCRIBING IS NOT SAVING, and the flag is what says so. Without it
	// BuildDataNode runs OnSaveMetaObject — the object's readiness to be WRITTEN
	// TO A DATABASE — and a half-built object legitimately refuses: an
	// accumulation register with no recorder yet answers "Doesn't have any
	// recorder" and describes nothing.
	//
	// That refusal is correct for a save and wrong for a read, and it made the
	// half-built objects the ones you most need to look at invisible — you
	// cannot finish what you cannot see.
	return object->BuildDataNode(node, saveToFileFlag);
}

bool ibApplicationWritesInWords(const ibMetaData* metaData)
{
	if (metaData == nullptr || !metaData->IsOpen())
		return false;

	const ibValueMetaObjectApplication* application =
		dynamic_cast<const ibValueMetaObjectApplication*>(metaData->GetRootMetaObject());
	if (application == nullptr)
		return false;

	return application->GetCompileSyntax() == ibProgramSyntax::syntax_ves;
}

std::function<ibString(ibClassId)> ibMetaTypeResolver(const ibMetaData* metaData)
{
	return [metaData](ibClassId clsid) -> ibString {

		const ibCtorMetaValueType* typeCtor = metaData != nullptr
			? metaData->GetTypeCtor(clsid) : nullptr;

		if (typeCtor != nullptr)
			return typeCtor->GetClassName();

		// ⭐ AND THE TYPES THAT ARE NOT AN APPLICATION'S OWN still have names. A ctor answers for
		// what an APPLICATION declares — a catalogue's reference, an enum member; ask it about
		// `Number` or `String` and it has nothing to say, so the id fell through as a bare number.
		// Nobody reading `"t": "104754294576172486"` learns anything from it (measured 2026-09-02,
		// the first value a sandbox serialized: the type of 42 came back as seventeen digits).
		//
		// ⚠ AND THE FALLBACK MUST NOT RAISE. Both `GetNameObjectFromId` overloads are assertions —
		// they report "object with id … does not exist" rather than answering nothing, which is
		// right where a missing type is a fault and wrong here: this is a RENDERING, called for
		// whatever a value happens to be, and an unknown id is a line of output, not an error.
		//
		// So the registry is asked through the non-throwing door instead. A primitive's name lives
		// there — `Number`, `String`, `Date` are registered types like any other.
		if (const ibCtorAbstractType* staticCtor = ibValue::GetAvailableCtor(clsid))
			return staticCtor->GetClassName();

		return ibString();
	};
}

ibString ibDescribeMetaObject(ibMetaData* metaData, const ibString& kind, const ibString& name)
{
	ibValueMetaObject* found = ibFindMetaObject(metaData, kind, name);
	if (found == nullptr)
		return ibEmptyString;

	ibDataNode node;
	if (!ibBuildMetaObjectNode(found, node))
		return ibEmptyString;

	ibJsonProvider provider;
	provider.SetTypeResolver(ibMetaTypeResolver(metaData));

	ibWriterMemory writer;
	if (!provider.Write(node, writer))
		return ibEmptyString;

	return ibString::FromUTF8(reinterpret_cast<const char*>(writer.pointer()), writer.size());
}
