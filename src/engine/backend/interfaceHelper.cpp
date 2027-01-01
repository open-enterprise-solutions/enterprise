#include "interfaceHelper.h"

#define interfaceBlock 0x200020

bool ibInterfaceObject::LoadInterface(ibReaderMemory& dataReader)
{
	m_interfaces.clear();
	ibMemoryBuffer buf;
	if (dataReader.r_chunk(interfaceBlock, buf)) {
		std::shared_ptr<ibReaderMemory> dataInterfaceReader(new ibReaderMemory(buf));
		unsigned int countInterface = dataInterfaceReader->r_u32();
		for (unsigned int idx = 0; idx < countInterface; idx++) {
			m_interfaces.emplace(dataInterfaceReader->r_s64());
		}
		return true;
	}

	return true;
}

bool ibInterfaceObject::SaveInterface(ibWriterMemory& dataWritter) const
{
	if (m_interfaces.empty())
		return true;
	ibWriterMemory dataRoleWritter;
	dataRoleWritter.w_u32(m_interfaces.size());
	for (auto id : m_interfaces) {
		dataRoleWritter.w_s64(id); // interface id — global
	}
	dataWritter.w_chunk(interfaceBlock, dataRoleWritter.buffer());
	return true;
}
