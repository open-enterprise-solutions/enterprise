#include "webConfig.h"

#include <algorithm>
#include <filesystem>

#include "core/fileConfig.h"
#include "core/fileSystem.h"
#include "core/localization/dictionary.h"   // _() — what a person publishing a base is told
#include "core/startProcess.h"              // ibProcessExists
#include "core/stringTokenizer.h"

namespace {

// A path of web.conf, made absolute against the web folder.
ibString Beside(const ibString& folder, const ibString& path)
{
	if (path.IsEmpty())
		return path;
	std::error_code error;
	return ibTextOf((std::filesystem::absolute(ibPathOf(folder), error) / ibPathOf(path)).lexically_normal().make_preferred());
}

bool IsSamePlace(const ibString& left, const ibString& right)
{
	std::error_code error;
	return std::filesystem::equivalent(ibPathOf(left), ibPathOf(right), error) && !error;
}

bool ReadPort(const ibFileConfig& conf, const ibString& path, const ibString& key, std::optional<std::uint16_t>& value, ibString& error)
{
	ibString written;
	if (!conf.Read(key, &written))
		return true;   // left as it was: HTTP on its default, HTTPS as the certificate says
	written = written.Strip(ibString::both);
	if (written.IsEmpty()) {
		value.reset();
		return true;
	}
	unsigned long number = 0;
	if (!written.ToULong(&number) || number > 65535) {
		error = ibString::Format(ibT("%s: %s=%s is not a port"), path, key, written);
		return false;
	}
	value = static_cast<std::uint16_t>(number);
	return true;
}

bool Written(ibFileConfig& conf, const ibString& path, ibString& error)
{
	if (conf.Flush())
		return true;
	error = ibString::Format(_("The file %s cannot be written"), path);
	return false;
}

} // namespace

ibString ibWebConfig::DefaultFolder()
{
	return ibProgramFolder() + ibFILE_SEP_PATH + ibT("web");
}

ibString ibWebConfig::GetConfPath() const
{
	return m_folder + ibFILE_SEP_PATH + ibT("web.conf");
}

ibString ibWebConfig::GetRunPath() const
{
	return m_folder + ibFILE_SEP_PATH + ibT("web.run");
}

bool ibWebConfig::Read(const ibString& folder, ibString& error)
{
	m_folder = folder;
	m_root = Beside(folder, ibT("www"));
	const ibString path = GetConfPath();
	const ibFileConfig conf(path);
	const auto said = [&conf](const ibString& key) { return conf.Read(key).Strip(ibString::both); };

	m_host = conf.Read(ibT("Host"), m_host).Strip(ibString::both);
	if (!ReadPort(conf, path, ibT("HttpPort"), m_httpPort, error) || !ReadPort(conf, path, ibT("HttpsPort"), m_httpsPort, error))
		return false;
	m_certificate = Beside(folder, said(ibT("Certificate")));
	m_privateKey = Beside(folder, said(ibT("PrivateKey")));
	// A certificate named and no HTTPS port said: HTTPS on the web's own (ibPort::WebSecure). Written empty — none.
	if (ibString https; !conf.Read(ibT("HttpsPort"), &https) && !m_certificate.IsEmpty())
		m_httpsPort = ibPort::WebSecure.m_first;
	if (const ibString root = said(ibT("Root")); !root.IsEmpty())
		m_root = Beside(folder, root);
	for (ibString origin : ibSplit(said(ibT("Origins")), ibT(','), ibT('\0')))
		if (origin = origin.Strip(ibString::both); !origin.IsEmpty())
			m_origins.push_back(origin);
	conf.Read(ibT("Workers"), &m_workers, 0L);
	conf.Read(ibT("ServiceWorkers"), &m_serviceWorkers, m_serviceWorkers);
	conf.Read(ibT("ServiceCalls"), &m_serviceCalls, m_serviceCalls);
	conf.Read(ibT("ServiceWait"), &m_serviceWait, m_serviceWait);

	ibString name;
	long cookie = 0;
	for (bool more = conf.GetFirstGroup(name, cookie); more; more = conf.GetNextGroup(name, cookie)) {
		const ibString at = ibT("/") + name + ibT("/");
		ibWebPublication publication;
		publication.m_name = name;
		publication.m_kind = said(at + ibT("Kind")).Lower();
		publication.m_directory = Beside(folder, said(at + ibT("Directory")));
		publication.m_locale = said(at + ibT("Locale"));
		const ibString debug = said(at + ibT("Debug")).Lower();
		publication.m_debug = debug == ibT("true") || debug == ibT("1");
		publication.m_address = said(at + ibT("Address"));
		publication.m_trusted = Beside(folder, said(at + ibT("Trusted")));
		if (publication.m_kind != ibT("firebird") && publication.m_kind != ibT("server")) {
			error = ibString::Format(ibT("%s: [%s] Kind=%s - a publication is firebird (a file base) or server"),
				path, name, publication.m_kind);
			return false;
		}
		m_publications.push_back(publication);
	}
	return true;
}

const ibWebPublication* ibWebConfig::FindPublication(const ibWebPublication& publication) const
{
	const auto found = std::find_if(m_publications.begin(), m_publications.end(), [&publication](const ibWebPublication& one) {
		return one.m_kind == publication.m_kind && (one.m_kind == ibT("server")
			? one.m_address.IsSameAs(publication.m_address, false) : IsSamePlace(one.m_directory, publication.m_directory)); });
	return found != m_publications.end() ? &*found : nullptr;
}

bool ibWebConfig::CheckName(const ibString& name, ibString& error)
{
	const auto stands = [](ibChar c) {
		return (c >= ibT('a') && c <= ibT('z')) || (c >= ibT('A') && c <= ibT('Z')) || (c >= ibT('0') && c <= ibT('9'))
			|| c == ibT('.') || c == ibT('_') || c == ibT('~') || c == ibT('-'); };
	if (!name.IsEmpty() && std::all_of(name.begin(), name.end(), stands))
		return true;
	error = _("The name stands in the address: Latin letters, digits and . _ ~ -");
	return false;
}

bool ibWebConfig::WritePublication(const ibWebPublication& publication, ibString& error) const
{
	ibFileConfig conf(GetConfPath());
	const ibString at = ibT("/") + publication.m_name + ibT("/");
	// What it does not say is not written: an empty key would say it is.
	const auto write = [&conf, &at](const ibChar* key, const ibString& value) {
		if (value.IsEmpty())
			conf.DeleteEntry(at + key);
		else
			conf.Write(at + key, value);
	};
	write(ibT("Kind"), publication.m_kind);
	write(ibT("Directory"), publication.m_directory);
	write(ibT("Locale"), publication.m_locale);
	write(ibT("Debug"), publication.m_debug ? ibString(ibT("true")) : ibString());
	write(ibT("Address"), publication.m_address);
	write(ibT("Trusted"), publication.m_trusted);
	return Written(conf, GetConfPath(), error);
}

bool ibWebConfig::DeletePublication(const ibString& name, ibString& error) const
{
	ibFileConfig conf(GetConfPath());
	conf.DeleteGroup(name);
	return Written(conf, GetConfPath(), error);
}

bool ibWebConfig::WriteHttpPort(std::uint16_t port, ibString& error) const
{
	ibFileConfig conf(GetConfPath());
	conf.Write(ibT("HttpPort"), static_cast<long>(port));
	return Written(conf, GetConfPath(), error);
}

bool ibWebConfig::WriteRunFile(const ibWebRun& run) const
{
	ibRemoveFile(GetRunPath());
	ibFileConfig file(GetRunPath());
	ibString names;
	for (const ibString& name : run.m_names)
		names += (names.IsEmpty() ? ibT("") : ibT(",")) + name;
	file.Write(ibT("Url"), run.m_url);
	file.Write(ibT("Names"), names);
	file.Write(ibT("Pid"), run.m_pid);   // last: a file half written names nobody
	return file.Flush();
}

bool ibWebConfig::ReadRunFile(ibWebRun& run) const
{
	const ibFileConfig file(GetRunPath());
	if (!file.Read(ibT("Url"), &run.m_url) || !file.Read(ibT("Pid"), &run.m_pid) || !ibProcessExists(run.m_pid))
		return false;
	run.m_names = ibSplit(file.Read(ibT("Names")), ibT(','), ibT('\0'));
	return true;
}

bool ibWebConfig::HasRunFile() const
{
	return ibFileExists(GetRunPath());
}

bool ibWebConfig::RemoveRunFile() const
{
	return ibRemoveFile(GetRunPath());
}
