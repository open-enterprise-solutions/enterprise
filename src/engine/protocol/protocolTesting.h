#ifndef __PROTOCOL_TESTING_H__
#define __PROTOCOL_TESTING_H__

// WHAT THE TESTING APPLICATION SAYS TO ITS SERVER, beside what every client says (protocol.h).

#include "protocol/protocol.h"

namespace ibProtocol::ibSchema {

	// THE SCENARIOS ATTACHED TO THE BASE (ibKind::Scenarios) — Scenarios {Id, Name, Changed}, Users {User, Name, Title, Current}, Roles
	// {Name, Title}. With {Tab}, a scenario from a file that tab holds is the only one. Asked with {Known} it says how the run goes and
	// nothing else, so that a window may ask it again and again: Run — which one it is, a later one's number is greater; Active — it
	// has not ended; Left — how many wait their turn; Running {Scenario, Person, Name, Milliseconds} — what runs now, the test it is
	// at; Lines {Scenario, Person, Name, Result, Title, Said, Output, Milliseconds} — what came out, in the order it did, past the first
	// Known: Result as a program reads it, Title as a person does.
	// Its commands, of the schemas' own (ibCommand):
	//   Open {} — the tab of the list; {Id} — that scenario, its module's editor; Create {Name} — a new one, and its editor;
	//   Set {Id, Name} — named anew; Load {File} — one read from an uploaded file into the list, in place of the one of its name;
	//   Save {Id, File} — one written into that file; Remove {Id};
	//   Start {Scenarios {Id} or {File}, Runners {User} or {Roles}, AtOnce, Repeat} — each scenario, an attached one or one of an uploaded
	//   file, as each of those: a user, or the roles' names with a comma between, under those alone; {Tab} — the one that tab holds.
	//   Answered as it begins; what it wrote is taken back.
	//   Stop (its own, ibCommand) — nothing more is begun, and what runs is stopped;
	//   Report (its own) — what the last run came to, as a sheet in a tab of its own: grouped, saved and printed as any; {File} — put
	//   into that file instead, in the format of its extension, to be downloaded.
	namespace ibScenarios {

		inline constexpr const char* Scenarios    = "Scenarios";
		inline constexpr const char* Users        = "Users";
		inline constexpr const char* Runners      = "Runners";
		inline constexpr const char* AtOnce       = "AtOnce";      // how many run beside each other
		inline constexpr const char* Repeat       = "Repeat";      // how many times each
		inline constexpr const char* Known        = "Known";       // the lines the window has
		inline constexpr const char* Run          = "Run";
		inline constexpr const char* Active       = "Active";
		inline constexpr const char* Left         = "Left";
		inline constexpr const char* Running      = "Running";
		inline constexpr const char* Lines        = "Lines";
		inline constexpr const char* Scenario     = "Scenario";
		inline constexpr const char* Person       = "Person";
		inline constexpr const char* Output       = "Output";      // what the scenario said to the person meanwhile
		inline constexpr const char* Tab          = "Tab";
		inline constexpr const char* Id           = "Id";          // a scenario's, by the guid
		inline constexpr const char* File         = "File";        // an uploaded file's id
		inline constexpr const char* Changed      = "Changed";
		inline constexpr const char* User         = "User";        // by the guid; empty - whoever sits at the window
		inline constexpr const char* Current      = "Current";     // the user who asks
		inline constexpr const char* Roles        = "Roles";
		inline constexpr const char* Name         = "Name";
		inline constexpr const char* Title        = "Title";
		inline constexpr const char* Result       = "Result";      // ibResult
		inline constexpr const char* Said         = "Said";        // what did not come out as expected; why it was skipped
		inline constexpr const char* Milliseconds = "Milliseconds";

		enum class ibCommand : int {
			Report = 100,
			Stop   = 101,
		};

		enum class ibResult : int {
			Passed  = 0,
			Failed  = 1,
			Skipped = 2,
			Stopped = 3,   // what kept a scenario from its end - no test's
			Message = 4,   // what a scenario said outside its tests
		};

	}

}

#endif
