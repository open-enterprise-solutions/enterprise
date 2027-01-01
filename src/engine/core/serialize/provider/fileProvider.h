#ifndef __SERIALIZE_FILE_PROVIDER_H__
#define __SERIALIZE_FILE_PROVIDER_H__

#include "core/serialize/dataBuilder.h"
#include <functional>

// ⭐ AN APPLICATION AS A DIRECTORY OF FILES — for a repository and its diffs. A node is a file, written in the
// engine's one JSON form of a node (ibJsonProvider), and named by what it is: `SharedModule/Main/node.json`, its
// children in folders under it, a text of several lines and a binary beside it in a file of its own (`Module.txt`;
// from inside a value — the names on the way, `ObjectModule.Module.txt`). The root is `application.json`.
//
// ⭐ LAID OUT IN MEMORY FIRST — `files`, a node holding one field a file: its path and its bytes. The files are written
// where the directory is and the tree is read where the application is, and in a studio those are two
// machines: the set travels between them as one node (its binary form), and only Publish and Collect touch a disk.
class CORE_API ibFileProvider {
public:
	// clsid <-> name, as ibJsonProvider's: a folder is named by the type (Catalog/Goods), and a node file says its type
	// by name where the name reads back as the same type — by number where it does not, or nothing could read it back.
	void SetTypeResolver(std::function<ibString(ibClassId)> fn) { m_resolveType = std::move(fn); }
	void SetTypeLookup(std::function<ibClassId(const ibString&)> fn) { m_lookupType = std::move(fn); }

	// The tree as files, and back — with the stamp of the format the files were written in (core/build.h): a newer one is
	// refused, an older one's tree is handed back as it was written, for its owner to bring up.
	bool Write(const ibDataNode& root, ibDataNode& files) const;
	bool Read(const ibDataNode& files, ibDataNode& root, class ibFormatStamp& stamp) const;

	// The set on a disk: published into a directory that holds an earlier export or nothing — never somebody's other
	// files — replaced whole or left as it was; and read out of one, the files its export names and no others.
	static bool Publish(const ibDataNode& files, const ibString& directory);
	static bool Collect(const ibString& directory, ibDataNode& files);

	// THE NAMES OF THE LAYOUT: the root's file, a node's in its folder, and the folders its children are in, a line each.
	static constexpr const ibChar* kManifest    = ibT("application.json");
	static constexpr const ibChar* kNodeFile    = ibT("node.json");
	static constexpr const ibChar* kFoldersFile = ibT("NodeFolders.txt");

private:
	std::function<ibString(ibClassId)>       m_resolveType;
	std::function<ibClassId(const ibString&)> m_lookupType;
};

#endif // __SERIALIZE_FILE_PROVIDER_H__
