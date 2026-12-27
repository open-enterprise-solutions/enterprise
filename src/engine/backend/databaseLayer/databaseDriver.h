#ifndef __DATABASE_DRIVER_H__
#define __DATABASE_DRIVER_H__

// THE DRIVERS OF THE BASES — one for each kind of a base, registered by the kind's name: server.conf's Kind, what the
// console of the clusters offers (appcluster-console). A base is opened by its kind and nothing above knows a driver by its
// class: a DBMS added is a driver registered beside its layer, and it stands in every list of kinds by that.
//
// A kind nobody registered is refused by its name: a build made without a driver says so instead of failing in silence, as
// release builds did for months with every OES_USE_* macro dropped.

#include "backend/backend.h"

#include <memory>
#include <vector>

class ibDatabaseLayer;

// One instance for the whole process; it holds nothing of a base.
class BACKEND_API ibDatabaseDriver {
public:
	virtual ~ibDatabaseDriver() = default;

	// The DBMS as a person knows it: PostgreSQL.
	virtual ibString GetName() const = 0;
	// The base is a file in its folder; otherwise a database on a server that is named with it.
	virtual bool IsFile() const { return false; }

	// THE DATABASE OF A BASE, OPENED — `create`: made first when there is none; otherwise one that is not there is refused.
	// Throws, naming why; never null.
	virtual std::shared_ptr<ibDatabaseLayer> Open(const struct ibInstanceStorage& storage, bool create) const = 0;

	// THE DRIVER OF A KIND — throws when this build has none, naming those it has.
	static const ibDatabaseDriver& Get(const ibString& kind);
	// …the kinds, in their order of name.
	static std::vector<ibString> GetKinds();

	// The registration itself — DATABASE_DRIVER_REGISTER's. A second driver of one kind is refused: the first stays.
	static bool Register(const ibString& kind, std::unique_ptr<ibDatabaseDriver> driver);
};

// A DRIVER REGISTERED by its class and its kind, beside the layer it opens.
#define DATABASE_DRIVER_REGISTER(cls, kind) \
	static const bool s_databaseDriver_##cls = ibDatabaseDriver::Register(ibT(kind), std::make_unique<cls>())

#endif // !__DATABASE_DRIVER_H__
