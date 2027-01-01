#ifndef __UNATTENDED_RUN_H__
#define __UNATTENDED_RUN_H__

#include "frmclient/communicator.h"

#include <memory>
#include <vector>

// A RUN WITH NO WINDOW (--run) — logged in, the scenarios run to the end and told as they come to whoever started the program, the sheet
// written where it was asked for, and out. For a build, or a supplier's own run before an update is handed on.
//
// ⭐ WHAT IT CAME TO IS THE EXIT CODE: 0 - every test passed, 1 - one did not, 2 - it was not run, and no test at all is that too.
class ibUnattendedRun {
public:

	wxString m_folder;       // the scenarios of this folder's files, attached to nothing; none - those attached to the base
	wxString m_scenario;     // …of which this one alone, by its guid or its name; or the one in this file
	wxString m_person;       // as this user, by the guid or the name; none - as whoever logs in
	wxString m_report;       // the file of the sheet, in the format of its extension
	long     m_atOnce = 1;   // how many beside each other

	// …over that connection - none: it was not opened, and it is said already -, logged in as that user of the base.
	int Run(std::unique_ptr<ibProtocolConnection> connection, const ibString& user, const ibString& password);

	// A line for whoever started the program: its console, or where its output was sent.
	static void Say(const ibString& line);

private:

	bool Login(const ibString& user, const ibString& password);
	// What is to be run, put into `args`; false - there is nothing, and it is said why.
	bool Choose(ibProtocolNode& args);
	bool Follow();
	// A call to the server; false - refused, and it is said why.
	bool Call(ibProtocol::ibMethod method, const ibProtocolNode& params, ibProtocolNode& answer);
	bool Command(int command, const ibProtocolNode& args);

	std::unique_ptr<ibCommunicator> m_communicator;
	int       m_passed = 0, m_failed = 0, m_skipped = 0;
	long long m_milliseconds = 0;   // what the tests took, one after another
};

#endif
