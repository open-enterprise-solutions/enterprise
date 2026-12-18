#include "userInfo.h"

#include "appData.h"   // user_table macro
#include "databaseLayer/databaseQueryBuilder.h"   // L2 door — the whole sys_user DAO rides this (no raw ibDatabaseLayer / result set)
#include "databaseLayer/databaseErrorCodes.h"
#include "backend_exception.h"   // ibBackendException — a save refused for its name
#include "core/memory/memoryStream.h"

namespace {

// Chunk tags inside binaryData (DB) and the per-record blob (export buffer).
// Same numeric values for both — the format is shared, so an exported
// user imports back as it was.
constexpr unsigned int eBlockPswd = 0x0234530;
constexpr unsigned int eBlockRole = 0x0234540;
constexpr unsigned int eBlockLang = 0x0234550;

void ReadPasswordChunk(const ibMemoryBuffer& buffer, ibUserInfo& info)
{
	ibReaderMemory reader(buffer);
	// Atomic-on-success: a malformed chunk (length header corrupt past
	// field N) used to assign N-1 garbage strings into `info` before
	// the throw — the partial state defeated FillFromRow's own
	// chunk-level try/catch (info already had a non-empty password
	// from chunk garbage, so Verify against the user-typed password
	// failed even for users created without a password).  Read into
	// locals first, commit only after all four reads succeed.
	ibString g = reader.r_stringZ();
	ibString n = reader.r_stringZ();
	ibString f = reader.r_stringZ();
	ibString p = reader.r_stringZ();
	info.m_strUserGuid     = std::move(g);
	info.m_strUserName     = std::move(n);
	info.m_strUserFullName = std::move(f);
	info.m_strUserPassword = std::move(p);
}

void ReadRoleChunk(const ibMemoryBuffer& buffer, ibUserInfo& info)
{
	ibReaderMemory reader(buffer);
	const unsigned int count = reader.r_u32();
	info.m_roleArray.reserve(count);
	for (unsigned int idx = 0; idx < count; idx++) {
		ibUserInfo::ibUserRole entry;
		// The guid, the id and HOW the role combines with the user's others — the composition mode travels WITH
		// the membership, exactly like the id. A role the application no longer has keeps its guid here, and
		// downstream code resolves roles from m_roleArray, so an unknown guid degrades to "no access".
		entry.m_strRoleGuid = reader.r_stringZ();
		entry.m_miRoleId    = ibRoleId(reader.r_s64());
		entry.m_mode        = static_cast<ibRoleCompositionMode>(reader.r_s32());
		info.m_roleArray.emplace_back(std::move(entry));
	}
}

void ReadLanguageChunk(const ibMemoryBuffer& buffer, ibUserInfo& info)
{
	ibReaderMemory reader(buffer);
	ibString g = reader.r_stringZ();
	ibString c = reader.r_stringZ();
	info.m_strLanguageGuid = std::move(g);
	info.m_strLanguageCode = std::move(c);
}

ibMemoryBuffer WritePasswordChunk(const ibUserInfo& info)
{
	ibWriterMemory writer;
	writer.w_stringZ(info.m_strUserGuid);
	writer.w_stringZ(info.m_strUserName);
	writer.w_stringZ(info.m_strUserFullName);
	writer.w_stringZ(info.m_strUserPassword);
	return writer.buffer();
}

ibMemoryBuffer WriteRoleChunk(const ibUserInfo& info)
{
	ibWriterMemory writer;
	writer.w_u32(info.m_roleArray.size());
	for (const auto& role : info.m_roleArray) {
		writer.w_stringZ(role.m_strRoleGuid);
		writer.w_s64(role.m_miRoleId);   // the application's metaId
		writer.w_s32(role.m_mode);
	}
	return writer.buffer();
}

ibMemoryBuffer WriteLanguageChunk(const ibUserInfo& info)
{
	ibWriterMemory writer;
	writer.w_stringZ(info.m_strLanguageGuid);
	writer.w_stringZ(info.m_strLanguageCode);
	return writer.buffer();
}

// Common: populate identity columns from a sys_user result row, then
// crack open the binaryData blob into the same chunks Serialize/Deserialize
// use. Caller has already advanced the cursor onto the row of interest.
void FillFromRow(ibQueryResult& row, ibUserInfo& info)
{
	info.m_strUserGuid     = row.GetResultString(ibT("guid"));
	info.m_strUserName     = row.GetResultString(ibT("name"));
	info.m_strUserFullName = row.GetResultString(ibT("fullName"));

	ibMemoryBuffer buffer;
	row.GetResultBlob(ibT("binaryData"), buffer);
	ibReaderMemory reader(buffer);

	ibMemoryBuffer chunkPswd, chunkRole, chunkLang;

	// 🛑 AN ACCOUNT THAT DOES NOT READ IS REFUSED, NEVER READ IN PART. Each chunk was read under a catch that kept the
	// fields default — and the default of the password is none: a password chunk this build could not read let the
	// account in with an empty password (ibPasswordHash::Verify), a role chunk took its rights away without a word. An
	// absent chunk is a chunk written before it existed and keeps its default; a chunk whose layout changes takes a
	// new id, and the old one is still read (docs/private/format-freeze.md).
	// r_chunk APPENDS into the buffer (GetAppendBuf), so reset before each read — otherwise chunk N
	// is prefixed with chunk N-1's bytes and its first field (e.g. the role count) reads as garbage.
	try {
		if (reader.r_chunk(eBlockPswd, chunkPswd))
			ReadPasswordChunk(chunkPswd, info);
		if (reader.r_chunk(eBlockRole, chunkRole))
			ReadRoleChunk(chunkRole, info);
		if (reader.r_chunk(eBlockLang, chunkLang))
			ReadLanguageChunk(chunkLang, info);
	}
	catch (const ibCoreException& err) {
		ibBackendException::Error(_("The account '%s' cannot be read: %s"), info.m_strUserName, err.GetErrorDescription());
	}
}

// ⭐ A NAME IS ONE ACCOUNT, however it is spelled (#376): the name is kept as it was typed, and two are one when they
// differ only in case or in the spaces around them. A second "admin" beside "Admin" was another row, and a login by
// that name took whichever the base read first.
bool IsSameName(const ibString& name, const ibString& other)
{
	return name.TrimAll().IsSameAs(other.TrimAll(), /*caseSensitive*/false);
}

} // namespace

// Project exactly the columns FillFromRow consumes — guid / name / fullName / binaryData.
static ibQueryIR SysUserRowQuery(ibQueryExprPtr where)
{
	return ibQueryIR(ibProject(
		where ? ibFilter(ibScan(user_table), where) : ibScan(user_table),
		{ { ibCol(ibT("guid")),       ibEmptyString },
		  { ibCol(ibT("name")),       ibEmptyString },
		  { ibCol(ibT("fullName")),   ibEmptyString },
		  { ibCol(ibT("binaryData")), ibEmptyString } }));
}

ibUserInfo ibUserInfo::Read(const ibGuid& userGuid)
{
	ibUserInfo info;
	if (!userGuid.isValid())
		return info;

	// No catch, as HasAny and ListAll. A failed read came back as no such user: the login said "reason=unknown" while
	// the base refused every statement (#790), and the studio's save took the empty password for the stored one.
	ibDatabaseQueryBuilder q;
	ibQueryResult result = q.ExecuteIR(SysUserRowQuery(
		ibBinOp(ibQueryBinOp::Eq, ibCol(ibT("guid")), ibConst(ibValue(userGuid.str())))));
	if (result.Next())
		FillFromRow(result, info);

	return info;
}

// "ADMIN", " admin " find "Admin": every road that names a user (the login, a job's run-as, MCP) comes through here, so
// none of them tells two spellings apart. Matched over the names (ListAll, no blob) in the engine's own fold — the same
// on every driver (SQLite's LOWER folds no letter past ASCII).
ibUserInfo ibUserInfo::Read(const ibString& userName)
{
	if (userName.TrimAll().IsEmpty())
		return ibUserInfo();

	for (const Brief& user : ListAll()) {
		if (IsSameName(user.m_strUserName, userName))
			return Read(ibGuid(user.m_strUserGuid));
	}

	return ibUserInfo();
}

bool ibUserInfo::HasAny()
{
	// No catch. A missing connection or a failed statement used to come back
	// as false, and an empty name was then accepted as open access.
	ibDatabaseQueryBuilder q;
	ibQueryResult result = q.ExecuteIR(
		ibQueryIR(ibProject(ibScan(user_table), { { ibCol(ibT("name")), ibEmptyString } })));
	return result.Next();
}

std::vector<ibUserInfo::Brief> ibUserInfo::ListAll()
{
	// No catch. A failed read used to come back as an empty vector, and
	// MCP user_list then said there were no accounts at all.
	std::vector<Brief> list;
	ibDatabaseQueryBuilder q;
	ibQueryResult result = q.ExecuteIR(ibQueryIR(ibProject(ibScan(user_table),
		{ { ibCol(ibT("guid")),     ibEmptyString },
		  { ibCol(ibT("name")),     ibEmptyString },
		  { ibCol(ibT("fullName")), ibEmptyString } })));

	while (result.Next()) {
		Brief entry;
		entry.m_strUserGuid     = result.GetResultString(ibT("guid"));
		entry.m_strUserName     = result.GetResultString(ibT("name"));
		entry.m_strUserFullName = result.GetResultString(ibT("fullName"));
		list.emplace_back(std::move(entry));
	}
	return list;
}

bool ibUserInfo::Save(const ibUserInfo& info)
{
	// ⭐ A NAME NOBODY ELSE HOLDS, OR NONE IS SAVED — refused with the reason, which the person can act on: no name,
	// or one another account is known by. The account itself may keep its name or spell it anew ("admin" → "Admin").
	if (info.m_strUserName.TrimAll().IsEmpty())
		ibBackendException::Error(_("A user must have a name."));
	const ibUserInfo holder = Read(info.m_strUserName);
	if (holder.IsOk() && ibGuid(holder.m_strUserGuid) != ibGuid(info.m_strUserGuid))
		ibBackendException::Error(_("A user named \"%s\" already exists."), holder.m_strUserName);

	// The default-ctor builder resolves to CurrentHolder = the db_query channel's thread holder —
	// the dedicated channel for infra-level writes that must stay out of any user session's TX
	// (the pool never resolves a session holder here; session work passes its holder explicitly).
	ibWriterMemory writer;
	writer.w_chunk(eBlockPswd, WritePasswordChunk(info));
	writer.w_chunk(eBlockRole, WriteRoleChunk    (info));
	writer.w_chunk(eBlockLang, WriteLanguageChunk(info));

	// One UPSERT, match on guid — the door renders ON CONFLICT (PG/SQLite) vs
	// UPDATE OR INSERT … MATCHING (FB), so the per-driver fork is gone. The blob binds via ibConstBlob.
	try {
		ibDatabaseQueryBuilder q;
		q.Execute(ibUpsert(user_table, {
			{ ibT("guid"),       ibConst(ibValue(info.m_strUserGuid)) },
			{ ibT("name"),       ibConst(ibValue(info.m_strUserName)) },
			{ ibT("fullName"),   ibConst(ibValue(info.m_strUserFullName)) },
			{ ibT("changed"),    ibConst(ibValue(ibDateTime::Now())) },
			{ ibT("dataSize"),   ibConst(ibValue(static_cast<unsigned int>(writer.size()))) },
			{ ibT("binaryData"), ibConstBlob(writer.pointer(), writer.size()) },
		}, { ibT("guid") }));
		return true;   // a real failure THROWS (caught below); the affected-row count is not an error
	}
	catch (...) { return false; }
}

bool ibUserInfo::Delete(const ibGuid& userGuid)
{
	if (!userGuid.isValid())
		return false;
	try {
		ibDatabaseQueryBuilder q;
		q.Execute(ibDelete(user_table,
			ibBinOp(ibQueryBinOp::Eq, ibCol(ibT("guid")), ibConst(ibValue(userGuid.str())))));
		return true;   // deleting an absent user (0 rows) is success; a real failure THROWS
	}
	catch (...) { return false; }
}

void ibUserInfo::Serialize(ibWriterMemory& writer) const
{
	writer.w_stringZ(m_strUserGuid);
	writer.w_stringZ(m_strUserName);
	writer.w_stringZ(m_strUserFullName);
	writer.w_chunk(eBlockPswd, WritePasswordChunk(*this));
	writer.w_chunk(eBlockRole, WriteRoleChunk    (*this));
	writer.w_chunk(eBlockLang, WriteLanguageChunk(*this));
}

ibUserInfo ibUserInfo::Deserialize(ibReaderMemory& reader)
{
	ibUserInfo info;
	info.m_strUserGuid     = reader.r_stringZ();
	info.m_strUserName     = reader.r_stringZ();
	info.m_strUserFullName = reader.r_stringZ();

	ibMemoryBuffer chunk;
	// r_chunk APPENDS into the buffer — reset before each read so chunk N is not prefixed with N-1.
	chunk.SetDataLen(0); if (reader.r_chunk(eBlockPswd, chunk)) ReadPasswordChunk(chunk, info);
	chunk.SetDataLen(0); if (reader.r_chunk(eBlockRole, chunk)) ReadRoleChunk    (chunk, info);
	chunk.SetDataLen(0); if (reader.r_chunk(eBlockLang, chunk)) ReadLanguageChunk(chunk, info);
	return info;
}
