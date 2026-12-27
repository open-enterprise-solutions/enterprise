#include "serverConfig.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

#ifndef __IBMSW__
#include <sys/stat.h>
#endif

#include "core/crypto/fieldCipher.h"
#include "core/fileConfig.h"   // ibFileConfig - the config; values as written, a Windows path keeps its backslashes
#include "core/fstring.h"
#include "core/guid.h"
#include "core/localization/dictionary.h"   // _() - what a person is told of a base they asked for
#include "core/fileSystem.h"
#include "core/server/clusterControl.h"   // ibClusterControl::TokenFile
#include "core/utils/base64.h"   // ibBase64 — the key's file and a sealed secret, in text

namespace {

// What a sealed secret starts with.
const ibChar* const kSealed = ibT("enc:");

// The cluster's token: as many random bytes as a key has.
constexpr std::size_t kTokenBytes = ibFieldCipher::kKeySize;

// The field a secret is bound to — a sealed value moved to another base or another key does not open.
ibCipherContext SecretContext(const std::vector<unsigned char>& key, const ibString& base, const ibString& name)
{
	ibCipherContext context;
	context.m_key   = key;
	context.m_field = (base + ibT("/") + name).ToUtf8();
	return context;
}

// The whole file, as its bytes — false when it cannot be opened or read.
bool ReadAll(const ibString& path, std::string& bytes)
{
	std::ifstream file(ibPathOf(path), std::ios::binary);
	if (!file)
		return false;
	bytes.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	return !file.bad();
}

// `bytes` as the whole file, made or replaced — false when it cannot be written.
bool WriteAll(const ibString& path, const std::string& bytes)
{
	std::ofstream file(ibPathOf(path), std::ios::binary | std::ios::trunc);
	file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
	file.close();
	return !file.fail();
}

} // namespace

ibServerConfig::ibServerConfig(const ibString& folder) :
	m_folder(ibTextOf((ibPathOf(folder) / "").parent_path())),   // one spelling, no trailing separator
	m_confPath(m_folder + ibFILE_SEP_PATH + ibT("server.conf")),
	m_administratorsPath(m_folder + ibFILE_SEP_PATH + ibT("administrators.conf"))
{
}

ibString ibServerConfig::DefaultFolder()
{
	return ibProgramFolder() + ibFILE_SEP_PATH + ibT("server");
}

bool ibServerConfig::HasConf() const
{
	return ibFileExists(m_confPath);
}

bool ibServerConfig::CreateConf(ibString& error) const
{
	std::error_code made;
	std::filesystem::create_directories(ibPathOf(m_folder), made);
	if (WriteAll(m_confPath, "; the bases of the application cluster - core/server/serverConfig.h says what a group takes\n"))
		return true;
	error = ibString::Format(ibT("the config %s cannot be made"), m_confPath);
	return false;
}

bool ibServerConfig::LoadKey(ibString& error)
{
	const ibString path = m_folder + ibFILE_SEP_PATH + ibT("server.key");

	if (ibFileExists(path)) {
		std::string read;
		if (!ReadAll(path, read)) {
			error = ibString::Format(ibT("the key %s cannot be read"), path);
			return false;
		}
		ibString text = ibString::FromUTF8(read.data(), read.size());
		text.Trim().Trim(false);
		ibMemoryBuffer raw;
		if (!ibBase64::Read(text, raw) || raw.GetDataLen() != ibFieldCipher::kKeySize) {
			error = ibString::Format(ibT("the key %s is not a key"), path);
			return false;
		}
		const unsigned char* bytes = static_cast<const unsigned char*>(raw.GetData());
		m_key.assign(bytes, bytes + raw.GetDataLen());
		return true;
	}

	// The first start of this installation: a key of its own, never one shipped in the release.
	std::vector<unsigned char> key = ibFieldCipher::Random(ibFieldCipher::kKeySize);
	if (key.size() != ibFieldCipher::kKeySize) {
		error = ibT("the platform gave no randomness for a key");
		return false;
	}
	std::error_code made;
	std::filesystem::create_directories(ibPathOf(m_folder), made);
	std::string line;
	ibBase64::Append(line, key.data(), key.size());
	line += '\n';
	if (!WriteAll(path, line)) {
		error = ibString::Format(ibT("the key %s cannot be written"), path);
		return false;
	}
#ifndef __IBMSW__
	::chmod(path.ToUtf8().c_str(), S_IRUSR | S_IWUSR);   // the server's user alone
#endif
	ibAppServerSay(ibJournalMark::Info, ibT("a new key for this installation: %s - keep it with the config"), path);
	m_key = std::move(key);
	return true;
}

bool ibServerConfig::WriteClusterToken(ibString& token, ibString& error) const
{
	const std::vector<unsigned char> random = ibFieldCipher::Random(kTokenBytes);
	if (random.size() != kTokenBytes) {
		error = ibT("the platform gave no randomness for the cluster's token");
		return false;
	}
	// In hex: it goes in a query as it is.
	static const char digits[] = "0123456789abcdef";
	std::string line;
	for (const unsigned char byte : random) {
		line += digits[byte >> 4];
		line += digits[byte & 0x0F];
	}

	const ibString path = m_folder + ibFILE_SEP_PATH + ibString(ibClusterControl::TokenFile);
	if (!WriteAll(path, line)) {
		error = ibString::Format(ibT("the cluster's token %s cannot be written"), path);
		return false;
	}
#ifndef __IBMSW__
	::chmod(path.ToUtf8().c_str(), S_IRUSR | S_IWUSR);   // the server's user alone
#endif
	token = ibString::FromUTF8(line.data(), line.size());
	return true;
}

bool ibServerConfig::ReadClusterToken(ibString& token, ibString& error) const
{
	const ibString path = m_folder + ibFILE_SEP_PATH + ibString(ibClusterControl::TokenFile);
	// No file is an answer, not a fault — the tray asks every two seconds.
	if (!ibFileExists(path)) {
		error = ibString::Format(_("The cluster of the folder %s is not started."), m_folder);
		return false;
	}
	std::string read;
	if (!ReadAll(path, read)) {
		error = ibString::Format(ibT("the cluster's token %s cannot be read"), path);
		return false;
	}
	token = ibString::FromUTF8(read.data(), read.size()).TrimAll();
	if (token.IsEmpty()) {
		error = ibString::Format(ibT("the cluster's token %s is empty"), path);
		return false;
	}
	return true;
}

bool ibServerConfig::RemoveClusterToken(ibString& error) const
{
	const ibString path = m_folder + ibFILE_SEP_PATH + ibString(ibClusterControl::TokenFile);
	if (!ibFileExists(path) || ibRemoveFile(path))
		return true;
	error = ibString::Format(ibT("the cluster's token %s cannot be removed"), path);
	return false;
}

bool ibServerConfig::CheckInstance(const ibConfiguredInstance& instance, ibString& error)
{
	const auto isLine = [](const ibString& text) {
		return std::none_of(text.begin(), text.end(), [](ibChar c) { return c < ibT(' '); }); };
	for (const ibString* const text : { &instance.m_name, &instance.m_path, &instance.m_server, &instance.m_port, &instance.m_database,
			&instance.m_user })
		if (!isLine(*text)) {
			error = _("A line break or another control character stands in the settings of the base.");
			return false;
		}

	// The name is a group of the config and a part of the address the clients come in by.
	ibString trimmed = instance.m_name;
	trimmed.Trim().Trim(false);
	if (trimmed.IsEmpty() || trimmed != instance.m_name
		|| instance.m_name.find_first_of(ibT("/\\[]?#%\"")) != ibString::npos) {
		error = ibString::Format(_("'%s' is no name for a base: it stands in the address, so no blanks round it and none of / \\ [ ] ? # %% \""),
			instance.m_name);
		return false;
	}
	unsigned long port = 0;
	if (!instance.m_port.IsEmpty() && (!instance.m_port.ToULong(&port) || port == 0 || port > 65535)) {
		error = ibString::Format(_("'%s' is not a port."), instance.m_port);
		return false;
	}
	if (instance.m_processes > ibPort::Workers.m_count) {
		error = ibString::Format(_("A cluster has ports for %u servers, and the base is given %u."),
			static_cast<unsigned>(ibPort::Workers.m_count), instance.m_processes);
		return false;
	}
	return true;
}

bool ibServerConfig::WriteInstance(const ibConfiguredInstance& instance, ibString& error) const
{
	ibFileConfig conf(m_confPath);
	const ibString at = ibT("/") + instance.m_name + ibT("/");
	// What it does not say is not written: an empty key would say it is.
	const auto write = [&conf, &at](const ibChar* key, const ibString& value) {
		if (value.IsEmpty())
			conf.DeleteEntry(at + key);
		else
			conf.Write(at + key, value);
	};
	write(ibT("Kind"), instance.m_kind);
	write(ibT("Id"), instance.m_id);
	write(ibT("Path"), instance.m_path);
	write(ibT("Server"), instance.m_server);
	write(ibT("Port"), instance.m_port);
	write(ibT("Database"), instance.m_database);
	write(ibT("User"), instance.m_user);
	write(ibT("Password"), instance.m_password);
	write(ibT("Processes"), instance.m_processes > 1 ? ibString::Format(ibT("%u"), instance.m_processes) : ibString());
	if (conf.Flush())
		return true;
	error = ibString::Format(ibT("the config %s cannot be written"), m_confPath);
	return false;
}

bool ibServerConfig::DeleteInstance(const ibString& name, ibString& error) const
{
	ibFileConfig conf(m_confPath);
	conf.DeleteGroup(name);
	if (conf.Flush())
		return true;
	error = ibString::Format(ibT("the config %s cannot be written"), m_confPath);
	return false;
}

std::vector<ibClusterAdministrator> ibServerConfig::ReadAdministrators() const
{
	std::vector<ibClusterAdministrator> administrators;
	const ibFileConfig conf(m_administratorsPath);
	ibString group;
	long cookie = 0;
	for (bool more = conf.GetFirstGroup(group, cookie); more; more = conf.GetNextGroup(group, cookie))
		administrators.push_back({ group, conf.Read(ibT("/") + group + ibT("/Password")) });
	return administrators;
}

bool ibServerConfig::WriteAdministrator(const ibClusterAdministrator& administrator, ibString& error) const
{
	const ibString& name = administrator.m_name;
	if (name.IsEmpty() || name.find_first_of(ibT("/[]\r\n")) != ibString::npos) {
		error = ibString::Format(_("'%s' is no name for an administrator."), name);
		return false;
	}
	ibFileConfig conf(m_administratorsPath);
	conf.Write(ibT("/") + name + ibT("/Password"), administrator.m_password);
	if (conf.Flush())
		return true;
	error = ibString::Format(ibT("%s cannot be written"), m_administratorsPath);
	return false;
}

bool ibServerConfig::DeleteAdministrator(const ibString& name, ibString& error) const
{
	ibFileConfig conf(m_administratorsPath);
	if (!conf.DeleteGroup(name)) {
		error = ibString::Format(_("The cluster has no administrator '%s'."), name);
		return false;
	}
	if (conf.Flush())
		return true;
	error = ibString::Format(ibT("%s cannot be written"), m_administratorsPath);
	return false;
}

std::vector<ibConfiguredInstance> ibServerConfig::ReadInstances() const
{
	std::vector<ibConfiguredInstance> instances;
	const ibFileConfig conf(m_confPath);

	ibString group;
	long cookie = 0;
	for (bool more = conf.GetFirstGroup(group, cookie); more; more = conf.GetNextGroup(group, cookie)) {
		const ibString at = ibT("/") + group + ibT("/");

		ibConfiguredInstance instance;
		instance.m_name       = group;
		instance.m_id         = conf.Read(at + ibT("Id"));
		instance.m_kind       = conf.Read(at + ibT("Kind")).Lower();
		instance.m_path       = conf.Read(at + ibT("Path"));
		instance.m_server     = conf.Read(at + ibT("Server"));
		instance.m_port       = conf.Read(at + ibT("Port"));
		instance.m_database   = conf.Read(at + ibT("Database"));
		instance.m_user       = conf.Read(at + ibT("User"));
		instance.m_password   = conf.Read(at + ibT("Password"));
		long processes = 1;
		conf.Read(at + ibT("Processes"), &processes, 1L);
		instance.m_processes  = processes > 1 ? static_cast<unsigned>(processes) : 1;

		instances.push_back(instance);
	}
	return instances;
}

ibString ibServerConfig::ReadHost() const
{
	return ibFileConfig(m_confPath).Read(ibT("/Host"), ibT("127.0.0.1"));
}

bool ibServerConfig::ReadPort(unsigned short& port, ibString& error) const
{
	ibString written = ibFileConfig(m_confPath).Read(ibT("/Port"));
	written.Trim().Trim(false);

	port = 0;
	if (written.IsEmpty())
		return true;

	unsigned long value = 0;
	if (!written.ToULong(&value) || value == 0 || value > 65535) {
		error = ibString::Format(ibT("Port=%s in %s is not a port"), written, m_confPath);
		return false;
	}
	port = static_cast<unsigned short>(value);
	return true;
}

void ibServerConfig::WritePort(unsigned short port) const
{
	ibFileConfig conf(m_confPath);
	conf.Write(ibT("/Port"), static_cast<long>(port));
	if (!conf.Flush())
		ibAppServerSay(ibJournalMark::Warning, ibT("the config %s cannot be written - port %u is not kept"),
			m_confPath, static_cast<unsigned>(port));
}

bool ibServerConfig::WriteHost(const ibString& host, ibString& error) const
{
	ibFileConfig conf(m_confPath);
	conf.Write(ibT("/Host"), host);
	if (conf.Flush())
		return true;
	error = ibString::Format(ibT("the config %s cannot be written"), m_confPath);
	return false;
}

void ibServerConfig::AssignIds(std::vector<ibConfiguredInstance>& instances) const
{
	ibFileConfig conf(m_confPath);

	bool assigned = false;
	for (ibConfiguredInstance& instance : instances) {
		if (!ibGuid(instance.m_id).isValid()) {
			instance.m_id = ibGuid(ibGuid::newGuid()).str();
			conf.Write(ibT("/") + instance.m_name + ibT("/Id"), instance.m_id);
			assigned = true;
		}
		if (instance.m_path.IsEmpty())
			instance.m_path = m_folder + ibFILE_SEP_PATH + instance.m_id;
	}

	if (assigned && !conf.Flush())
		ibAppServerSay(ibJournalMark::Warning, ibT("the config %s cannot be written - the new Ids are not kept"), m_confPath);
}

bool ibServerConfig::OpenSecret(const ibString& base, const ibString& name, const ibString& stored, ibString& secret,
	ibString& error) const
{
	secret.Clear();
	if (stored.IsEmpty())
		return true;

	ibString sealed;
	if (!stored.StartsWith(kSealed, &sealed)) {
		error = ibString::Format(ibT("%s/%s is written in plain text - seal it: appserver --set-password=%s/%s"),
			base, name, base, name);
		return false;
	}

	ibMemoryBuffer raw;
	const bool decoded = ibBase64::Read(sealed, raw);
	const unsigned char* bytes = static_cast<const unsigned char*>(raw.GetData());
	std::vector<unsigned char> plain;
	if (!decoded || !ibFieldCipher::Decrypt(std::vector<unsigned char>(bytes, bytes + raw.GetDataLen()),
			SecretContext(m_key, base, name), plain)) {
		error = ibString::Format(ibT("%s/%s does not open with this installation's key"), base, name);
		return false;
	}
	secret = ibString::FromUTF8(reinterpret_cast<const char*>(plain.data()), plain.size());
	return true;
}

bool ibServerConfig::SealSecret(const ibString& base, const ibString& name, const ibString& secret,
	ibString& error) const
{
	const std::string utf8 = secret.ToUtf8();
	const std::vector<unsigned char> plain(utf8.begin(), utf8.end());

	const std::vector<unsigned char> sealed = ibFieldCipher::Encrypt(plain, SecretContext(m_key, base, name));
	if (sealed.empty()) {
		error = ibString::Format(ibT("%s/%s could not be sealed"), base, name);
		return false;
	}

	ibFileConfig conf(m_confPath);
	ibString text(kSealed);
	ibBase64::Append(text, sealed.data(), sealed.size());
	conf.Write(ibT("/") + base + ibT("/") + name, text);
	if (!conf.Flush()) {
		error = ibString::Format(ibT("the config %s cannot be written"), m_confPath);
		return false;
	}
	return true;
}
