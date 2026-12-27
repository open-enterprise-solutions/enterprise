#include "clusterList.h"

#include <wx/file.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/stdpaths.h>

#include "core/core_exception.h"            // ibCoreException — a list that is not well-formed
#include "core/localization/dictionary.h"   // _()
#include "core/net/httpServer.h"            // ibIsLoopback
#include "core/server/clusterControl.h"
#include "core/xml/xmlDocument.h"
#include "core/xml/xmlText.h"
#include "protocol/connectionServer.h"      // ibProtocolConnectionServer::ParseAddress

namespace {

// Beside the launcher's list of bases.
wxFileName GetListFile()
{
	return wxFileName(wxStandardPaths::Get().GetUserDir(wxStandardPaths::Dir::Dir_Cache) + wxFileName::GetPathSeparator() + wxT("OES"),
		wxT("cluster_list.xml"));
}

// An entry's fields and their tags — read and written by this one list.
struct ibEntryField {
	const ibChar*              m_tag;
	ibString ibClusterEntry::* m_value;
};
constexpr ibEntryField kFields[] = {
	{ ibT("name"),    &ibClusterEntry::m_name },
	{ ibT("folder"),  &ibClusterEntry::m_folder },
	{ ibT("address"), &ibClusterEntry::m_address },
	{ ibT("user"),    &ibClusterEntry::m_user },
	{ ibT("trusted"), &ibClusterEntry::m_trusted },
};

} // namespace

bool ibParseClusterAddress(const ibString& address, ibString& host, int& port, bool& secure, ibString& error)
{
	// The address of a base without the base: the control stands on the same port, at a path of its own.
	ibString whole = address;
	whole.Trim().Trim(false);
	const bool named = whole.StartsWith(ibT("oes://")) || whole.StartsWith(ibT("oess://"));
	if (!named)
		whole = ibT("oess://") + whole;
	if (!whole.EndsWith(ibT("/")))
		whole += ibT("/");
	ibString base;
	if (!ibProtocolConnectionServer::ParseAddress(whole + (ibClusterControl::Path + 1), host, port, base, secure)) {
		error = ibString::Format(_("'%s' is not the address of a cluster: server[:port], over TLS, or oes://localhost[:port] on this machine."), address);
		return false;
	}
	if (!named)
		secure = !ibIsLoopback(host);
	if (!secure && !ibIsLoopback(host)) {
		error = ibString::Format(_("%s is another machine, and oes:// would carry the password there in the clear: write oess://."), host);
		return false;
	}
	return true;
}

std::vector<ibClusterEntry> ibReadClusterList()
{
	std::vector<ibClusterEntry> clusters;
	const wxLogNull noList;   // the first time there is none
	ibXmlDocument document;
	try {
		wxFile file;
		wxString text;
		if (file.Open(GetListFile().GetFullPath()) && file.ReadAll(&text, wxConvUTF8))
			document.Load(text, GetListFile().GetFullPath());
	}
	catch (const ibCoreException&) {
		return clusters;   // a list that is not well-formed is as none
	}
	if (document.GetRoot() == nullptr)
		return clusters;
	for (const ibXmlNode* item = document.GetRoot()->GetChildren(); item != nullptr; item = item->GetNext()) {
		if (item->GetName() != ibT("item"))
			continue;
		ibClusterEntry& entry = clusters.emplace_back();
		for (const ibXmlNode* field = item->GetChildren(); field != nullptr; field = field->GetNext())
			for (const ibEntryField& known : kFields)
				if (field->GetName() == known.m_tag && field->GetChildren() != nullptr)
					entry.*known.m_value = field->GetChildren()->GetContent();
	}
	return clusters;
}

bool ibWriteClusterList(const std::vector<ibClusterEntry>& clusters)
{
	ibXmlWriter writer(ibT("cluster_list.xml"), ibCodePage::Of(ibCodePage::kUtf8));
	writer.SetIndent(true);
	writer.WriteXmlDeclaration(ibT("UTF-8"));
	writer.WriteStartElement(ibT("clusters"), ibString());
	for (const ibClusterEntry& entry : clusters) {
		writer.WriteStartElement(ibT("item"), ibString());
		for (const ibEntryField& field : kFields) {
			if ((entry.*field.m_value).IsEmpty())
				continue;
			writer.WriteStartElement(field.m_tag, ibString());
			writer.WriteText(entry.*field.m_value);
			writer.WriteEndElement();
		}
		writer.WriteEndElement();
	}
	writer.WriteEndElement();
	writer.Finish();

	wxFileName path = GetListFile();
	path.Mkdir(wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
	wxFile file(path.GetFullPath(), wxFile::write);
	return file.IsOpened() && file.Write(writer.Take(), wxConvUTF8);
}
