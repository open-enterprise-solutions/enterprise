#include "scenarioInfo.h"

#include "appData.h"   // scenario_table macro
#include "backend_exception.h"
#include "core/memory/memoryStream.h"
#include "databaseLayer/databaseQueryBuilder.h"   // L2 door — sys_scenario rides this, as sys_user does (userInfo.cpp)

ibScenarioInfo ibScenarioInfo::Read(const ibGuid& scenarioGuid)
{
	ibScenarioInfo info;
	if (!scenarioGuid.isValid())
		return info;

	ibDatabaseQueryBuilder q;
	ibQueryResult result = q.ExecuteIR(ibQueryIR(ibProject(
		ibFilter(ibScan(scenario_table), ibBinOp(ibQueryBinOp::Eq, ibCol(ibT("guid")), ibConst(ibValue(scenarioGuid.str())))),
		{ { ibCol(ibT("guid")),       ibEmptyString },
		  { ibCol(ibT("name")),       ibEmptyString },
		  { ibCol(ibT("binaryData")), ibEmptyString } })));
	if (result.Next()) {
		info.m_strScenarioGuid = result.GetResultString(ibT("guid"));
		info.m_strName         = result.GetResultString(ibT("name"));
		result.GetResultBlob(ibT("binaryData"), info.m_data);
	}
	return info;
}

ibScenarioInfo ibScenarioInfo::Read(const ibString& scenarioName)
{
	for (const Brief& scenario : ListAll())
		if (scenario.m_strName.IsSameAs(scenarioName.TrimAll(), /*caseSensitive*/false))
			return Read(ibGuid(scenario.m_strScenarioGuid));
	return ibScenarioInfo();
}

std::vector<ibScenarioInfo::Brief> ibScenarioInfo::ListAll()
{
	std::vector<Brief> list;
	ibDatabaseQueryBuilder q;
	if (!q.TableExists(scenario_table))   // a base made before there were any (Save)
		return list;
	ibQueryResult result = q.ExecuteIR(ibQueryIR(ibSort(ibProject(ibScan(scenario_table),
		{ { ibCol(ibT("guid")),    ibEmptyString },
		  { ibCol(ibT("name")),    ibEmptyString },
		  { ibCol(ibT("changed")), ibEmptyString } }), { ibQuerySortKey{ ibCol(ibT("name")) } })));
	while (result.Next())
		list.push_back({ result.GetResultString(ibT("guid")), result.GetResultString(ibT("name")), result.GetResultDate(ibT("changed")) });
	return list;
}

void ibScenarioInfo::Save(const ibScenarioInfo& info)
{
	const ibString name = info.m_strName.TrimAll();
	if (name.IsEmpty())
		ibBackendException::Error(_("A scenario must have a name."));
	if (const ibScenarioInfo other = Read(name); other.IsOk() && other.m_strScenarioGuid != info.m_strScenarioGuid)
		ibBackendException::Error(_("A scenario named \"%s\" already exists."), other.m_strName);

	// Opening a base writes nothing into it: one made before scenarios gets their table with the first attached.
	ibApplicationInstance::CreateTableScenario();
	ibDatabaseQueryBuilder q;
	q.Execute(ibUpsert(scenario_table, {
		{ ibT("guid"),       ibConst(ibValue(info.m_strScenarioGuid)) },
		{ ibT("name"),       ibConst(ibValue(name)) },
		{ ibT("changed"),    ibConst(ibValue(ibDateTime::Now())) },
		{ ibT("dataSize"),   ibConst(ibValue(static_cast<unsigned int>(info.m_data.GetDataLen()))) },
		{ ibT("binaryData"), ibConstBlob(info.m_data.GetData(), info.m_data.GetDataLen()) },
	}, { ibT("guid") }));
}

void ibScenarioInfo::SaveToBuffer(ibMemoryBuffer& buffer)
{
	ibWriterMemory writer;
	unsigned int place = 0;
	for (const Brief& listed : ListAll()) {
		const ibScenarioInfo info = Read(ibGuid(listed.m_strScenarioGuid));
		ibWriterMemory one;
		one.w_stringZ(info.m_strScenarioGuid);
		one.w_stringZ(info.m_strName);
		one.w_chunk(1, info.m_data);
		writer.w_chunk(place++, one.buffer());
	}
	buffer = writer.buffer();
}

void ibScenarioInfo::LoadFromBuffer(const ibMemoryBuffer& buffer)
{
	for (const Brief& standing : ListAll())
		Delete(ibGuid(standing.m_strScenarioGuid));

	ibReaderMemory reader(buffer);
	ibReaderMemory* one = nullptr;
	std::uint64_t place = 0;
	while (!reader.eof() && (one = reader.open_chunk_iterator(place, one)) != nullptr) {
		ibScenarioInfo info;
		info.m_strScenarioGuid = one->r_stringZ();
		info.m_strName = one->r_stringZ();
		one->r_chunk(1, info.m_data);
		Save(info);
	}
}

void ibScenarioInfo::Delete(const ibGuid& scenarioGuid)
{
	ibDatabaseQueryBuilder q;
	q.Execute(ibDelete(scenario_table,
		ibBinOp(ibQueryBinOp::Eq, ibCol(ibT("guid")), ibConst(ibValue(scenarioGuid.str())))));
}
