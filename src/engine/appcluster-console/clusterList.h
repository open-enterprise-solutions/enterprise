#ifndef __CLUSTER_LIST_H__
#define __CLUSTER_LIST_H__

// THE CLUSTERS A PERSON STEERS — the list the console keeps for them, beside the launcher's list of bases. How each is
// reached and nothing more: no password, and nothing of what the cluster serves.

#include <vector>

#include "core/fstring.h"

struct ibClusterEntry {
	ibString m_name;
	ibString m_folder;    // this machine's: its server folder, and the token in it lets the console in…
	ibString m_address;   // …or any: [oes://|oess://]server[:port], entered as its administrator
	ibString m_user;
	ibString m_trusted;   // over TLS: a PEM file of the authorities trusted; empty — the system's store

	bool IsLocal() const { return !m_folder.IsEmpty(); }
	// Where it is, for a person: its folder, or its address.
	const ibString& GetPlace() const { return IsLocal() ? m_folder : m_address; }
};

// WHERE THE ADDRESS LEADS — `secure`: over TLS. The scheme left out: TLS, but on this machine's own address, where the
// clear is spoken. False, with why: not an address, or a password would cross a network in the clear.
bool ibParseClusterAddress(const ibString& address, ibString& host, int& port, bool& secure, ibString& error);

std::vector<ibClusterEntry> ibReadClusterList();
bool                        ibWriteClusterList(const std::vector<ibClusterEntry>& clusters);

#endif
