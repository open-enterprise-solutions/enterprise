#ifndef __COMMAND_RECEIVER_H__
#define __COMMAND_RECEIVER_H__

#include "frmserver/frmserver.h"            // FRMSERVER_API
#include "backend/backend_command.h"      // ibBackendCommandReceiver — the door EXTENDS the backend receiver (one chain)
#include "core/description/commandDescription.h"   //ibCommandDescription / ibCommandHop
#include "core/description/pictureDescription.h"   // ibPictureDescription (ResolveValueByPath out-picture)
#include "core/fstring.h"   // ibString
#include <vector>                          // std::vector (ResolveSubCommands out-list)

// The FRONTEND command receiver — the full DOOR. It EXTENDS the backend receiver (ibBackendCommandReceiver), so the
// inheritance reads as one chain: ibBackendCommandReceiver <- ibFrontendCommandReceiver <- the controls (a button /
// the command bar / a bar item). A projection INHERITS this so it IS-A door: it HOPS a command id path from the form
// gate and, at the leaf, RUNS or READS a command; it names whose commands it runs (GetCommandView), whose form is the
// gate, so there is no temporary door and no form passed twice. It stays on the FRONTEND (it hands out the look a client draws — the
// picture as described, sent by its id: ibBackendPicture::SendPicture); the backend base is the slice the
// command-source variant casts to, and this door IMPLEMENTS its WalkCommand (a walk that reads the leaf).
class FRMSERVER_API ibFrontendCommandReceiver : public ibBackendCommandReceiver {
public:

	virtual ~ibFrontendCommandReceiver() {}

	// ibBackendCommandReceiver — validate a binding for the variant. WALK the hops on THIS door (ResolveValueByPath):
	// a gone hop, or a leaf with no name, fails -> "<not found>". Defined once here; every control inherits it.
	virtual bool WalkCommand(const ibCommandDescription& desc, ibString* outText = nullptr) const override;

	// …and a path in words, among the commands the picker offers (GatherFormCommands): the first in its order wins, the
	// form's own first.
	virtual ibCommandDescription WalkCommand(const ibString& path) const override;

	// ibBackendCommandReceiver — the commands of this door's form, as the form editor's command tree writes them
	// (::WriteCommandTree over GetCommandGateForm): what the command-source picker offers. Nothing for no form.
	virtual void WriteCommandTree(class ibDataNode& node) const override;

	// The frame whose commands the door runs (as the form's main command view is the table its bar serves) — a button
	// the form it lives on, the command bar its owner (a table, the form), a bar item its bar's: what a typed command
	// pressed here runs on (ResolveCommandParameter), and whose form is the gate.
	virtual class ibValueFrame* GetCommandView() const = 0;

	// THE one command resolve — EVERY projection (button / bar / the inspector cell) calls this, so "does it exist +
	// what's its look" is decided in ONE place, never guessed per-surface. Walk the path (ResolveValueByPath); where
	// the walk is fragile (a tablebox command resolves the hop but vends an EMPTY caption / no icon in the studio)
	// fall back to the RELIABLE gather — the SAME set the picker offered. Returns whether the command EXISTS (walk
	// resolved OR gather has it); fills the readable caption (button/bar text), picture, whether it may be run now, the
	// full PATH name (the inspector cell text) and the command's key (ResolveValueByPath). WalkCommand is a thin wrapper
	// over this.
	bool ResolveCommand(const ibCommandDescription& desc, ibString& outCaption, ibPictureDescription& outPicture,
		bool* outEnabled = nullptr, ibString* outPath = nullptr, bool* outPictureAndText = nullptr,
		ibString* outShortcut = nullptr) const;

	// Walk the WHOLE command id path from the form gate and RUN the leaf command (a source object walks a path to
	// FETCH a value; this walks to RUN a command). Chains ExecuteValueByCommandHop hop by hop.
	bool ExecuteValueByPath(const ibCommandDescription& desc) const;

	// Same walk, but at the leaf it READS the command's own default look (caption + picture) and whether it may be run now
	// instead of running it — the command OWNS its look AND its behaviour; a projection shows this where it sets nothing
	// of its own, and OBEYS. outEnabled (optional): off where the action itself says so (Read again of an object not
	// written yet), and for one that changes data on a view-only form. FALSE = a hop no longer resolves
	// (the bound command was deleted / re-homed) — this failure is what the command-source check reads as "<not found>".
	// outShortcut: its key — a form command's or a metaobject command's own, a standard action's where it is the window's
	// (Update — F5): a data verb's key is its view's (ibCommandEntry::shortcut).
	bool ResolveValueByPath(const ibCommandDescription& desc, ibString& outCaption, ibPictureDescription& outPicture,
		bool* outEnabled = nullptr, bool* outPictureAndText = nullptr, ibString* outShortcut = nullptr) const;

	// HUB — a leaf command that is a GROUP projects as a dropdown, not a run. Resolve the leaf of `desc`; if it is a group — a
	// command that holds sub-commands, a standard action with a menu (ibStandardCommandSet::GetSubMenuById) — fill `out` with
	// the path of each: a command like any other, its look asked of ResolveCommand, a group again or run. False — a leaf
	// (the projection runs `desc` directly).
	bool ResolveSubCommands(const ibCommandDescription& desc, std::vector<ibCommandDescription>& out) const;

	// The form gate the walk starts from (also the ExecuteParameters a command handler receives) — the form of the frame
	// whose commands the door runs (GetCommandView). Public so a caller holding a door can reach its form WITHOUT
	// knowing the concrete projection (the command-source picker).
	class ibValueForm* GetCommandGateForm() const;
};

#endif
