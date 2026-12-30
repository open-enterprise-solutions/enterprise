////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : debugger - client part
////////////////////////////////////////////////////////////////////////////

#include "debugClient.h"

#include "core/fileSystem.h"                 // ibPathOf - the lock file a base is told by
#include "core/net/httpClient.h"             // the socket to a runtime's debug port

#include "backend/appData.h"                  // ibApplicationInstance - the base this studio is open on
#include "backend/metadataApplication.h"
#include "backend/session/session.h"
#include "backend/system/systemManager.h"   // Message — the standard door to whoever is watching

#include "core/memory/memoryStream.h"
#include "backend/job/jobRunByteCode.h"      // the request and the state that cross this wire whole
#include "backend/backend_exception.h"       // a frame that cannot be read is caught, not escaped
#if _USE_NET_COMPRESSOR == 1
#include "utils/fs/lz/lzhuf.h"
#endif 

///////////////////////////////////////////////////////////////////////
ibDebuggerClient* ibDebuggerClient::ms_debugClient = nullptr;
///////////////////////////////////////////////////////////////////////

namespace {

// The offset in either map's entry: the offset map holds it bare, the breakpoint map beside a condition.
static int& OffsetOf(int& entry) { return entry; }
static int& OffsetOf(ibDebuggerClient::ibBreakpoint& entry) { return entry.m_offset; }

// Module maps (m_listBreakpoint / m_listOffsetBreakpoint) are keyed by module GUID, matched
// case-insensitively via stringUtils::IsSameAs — so map::find can't be used. This is the
// one lookup the methods here kept inlining. Returns the inner (line -> entry) map, or null.
template <typename Entry>
static std::map<unsigned int, Entry>* FindModuleLines(
	std::map<ibString, std::map<unsigned int, Entry>>& modules, const ibString& guid)
{
	auto it = std::find_if(modules.begin(), modules.end(),
		[&guid](const auto& pair) { return stringUtils::IsSameAs(pair.first, guid); });
	return it != modules.end() ? &it->second : nullptr;
}

// Shift one module's (committedLine -> entry) map by `line_offset` lines for an edit at editor
// `line`. Each entry's CURRENT editor line is its committed line + its offset. A breakpoint's
// condition rides in the entry, so it moves with the line and needs nothing of its own.
//   atLineStart        — the edit was at column 0 of `line` (the whole line moved), so an entry
//                        sitting ON `line` shifts too; an edit later in the line leaves it in place.
//   collapseCollisions — on insert, when a following entry now lands on the same editor line as the
//                        one just shifted: true ERASES it (two breakpoints on one line collapse to
//                        one), false shifts it too (two committed lines must both keep moving).
template <typename Entry>
static void ShiftLineMap(std::map<unsigned int, Entry>& lines, unsigned int line, int line_offset,
                         bool atLineStart, bool collapseCollisions)
{
	auto it = lines.begin();
	while (it != lines.end()) {

		const unsigned int calc_line = it->first + OffsetOf(it->second);

		if (calc_line > line || (atLineStart && calc_line == line))
			OffsetOf(it->second) += line_offset;

		it = std::next(it);

		while (line_offset > 0 && it != lines.end() && (it->first + OffsetOf(it->second)) == calc_line) {
			if (collapseCollisions)
				it = lines.erase(it);
			else { OffsetOf(it->second) += line_offset; it = std::next(it); }
		}
	}
}

} // namespace
///////////////////////////////////////////////////////////////////////

ibDebuggerClient::ibDebuggerClient(ibMetaDataApplicationBase* metaData) :
	m_metaData(metaData),
	m_adapter(std::make_shared<ibDebuggerClientAdapter>()),
	m_enterLoop(false), m_connectionSuccess(false), m_numberOfConnectionAttempts(numberOfConnectionAttempts)
{
	// Always: it creates the table when it is missing and adds the condition column to one from before it.
	ibDebuggerClient::CreateBreakpointDatabase();
	ms_debugClient = this;
}

ibDebuggerClient::~ibDebuggerClient()
{
	// Each connection told to stop, and waited for: a connection on its way out tells its listeners and takes itself out
	// of the list (DeleteConnection), both under the list's lock — which the wait lets go of.
	{
		std::unique_lock<std::recursive_mutex> lock(m_connectionsMutex);
		for (ibDebuggerClientConnection* connection : m_listConnection)
			connection->m_stop = true;
		m_connectionsCv.wait(lock, [this] { return m_listConnection.empty(); });
	}
	// …and the adapter let go: a reply still queued for it finds it gone (CallAfter).
	m_adapter.reset();

	if (ms_debugClient == this)
		ms_debugClient = nullptr;
}

//special functions — each names the stop it is about, read under the lock it is parked under:
void ibDebuggerClient::Continue()
{
	std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_Continue);
	commandChannel.w_stringZ(m_currentSessionGuid);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerClient::StepOver()
{
	std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_StepOver);
	commandChannel.w_stringZ(m_currentSessionGuid);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerClient::StepInto()
{
	std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_StepInto);
	commandChannel.w_stringZ(m_currentSessionGuid);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerClient::StepOut()
{
	std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_StepOut);
	commandChannel.w_stringZ(m_currentSessionGuid);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerClient::Pause()
{
	std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_Pause);
	commandChannel.w_stringZ(m_currentSessionGuid);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

std::map<ibString, std::map<unsigned int, ibString>> ibDebuggerClient::GetBreakpoints() const
{
	std::map<ibString, std::map<unsigned int, ibString>> out;

	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
	for (const auto& module : m_listBreakpoint) {

		std::map<unsigned int, ibString>& lines = out[module.first];

		// THE SUM IS THE ADDRESS. A row is (committed line -> offset the edits since have moved it
		// by); either half alone points at a line nobody is looking at. Same arithmetic ShiftLineMap
		// does when it decides which rows an edit moves.
		for (const auto& line : module.second)
			lines[line.first + line.second.m_offset] = line.second.m_condition;
	}

	// A module whose last breakpoint was taken off keeps an empty row in the map, and reporting it
	// would read as "something is set here" — which is the one thing this must never say wrongly.
	for (auto it = out.begin(); it != out.end(); ) {
		if (it->second.empty()) it = out.erase(it);
		else ++it;
	}

	return out;
}

void ibDebuggerClient::Stop(bool kill)
{
	std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
	for (auto connection : m_listConnection) {
		connection->DetachConnection(kill);
	}
}

void ibDebuggerClient::InitializeModule(const ibString& strModuleName, unsigned int line_count)
{
	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
	m_listOffsetBreakpoint[strModuleName].clear();
	for (unsigned int i = 0; i < line_count; i++)
		m_listOffsetBreakpoint[strModuleName].emplace(i, 0);

	LoadBreakpointCollection(strModuleName);
}

void ibDebuggerClient::PatchModule(const ibString& strModuleName, unsigned int line, int line_offset, bool atLineStart)
{
	// Two maps shift the same way for this edit, differing only in collision handling:
	// breakpoints collapse onto one line; the dense committed<->editor offset map keeps all lines.
	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
	if (auto* breakpoints = FindModuleLines(m_listBreakpoint, strModuleName))
		ShiftLineMap(*breakpoints, line, line_offset, atLineStart, /*collapseCollisions*/ true);

	if (auto* offsets = FindModuleLines(m_listOffsetBreakpoint, strModuleName))
		ShiftLineMap(*offsets, line, line_offset, atLineStart, /*collapseCollisions*/ false);

	// …and nothing to the runtime: it counts the committed lines (CommandId_ToggleBreakpoint), and the edits since are
	// the editor's to count (Max, 2026-10-21: *"the studio keeps the patches, so as not to clutter the runtime"*).
}

bool ibDebuggerClient::SaveModule(const ibString& strModuleName, unsigned int line_count)
{
	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);

	//initialize breakpoint
	auto breakpoint_iterator = std::find_if(m_listBreakpoint.begin(), m_listBreakpoint.end(),
		[&strModuleName](const auto& pair) { return stringUtils::IsSameAs(pair.first, strModuleName); });

	if (breakpoint_iterator != m_listBreakpoint.end()) {

		// THE MOVED ROWS TAKEN OUT FIRST, ALL OF THEM, and only then written at their new lines: moved one by one, a row
		// moved onto the line of one still to move went out with it (5→7, then 7→9 left 9 alone).
		const ibString& module = breakpoint_iterator->first;
		std::map<unsigned int, ibBreakpoint>& list_breakpoint = breakpoint_iterator->second, moduleBreakpointsNew;
		for (const auto& [line, breakpoint] : list_breakpoint) {
			if (breakpoint.m_offset != 0 && !RemoveBreakpointInDB(module, line))
				return false;
		}
		for (const auto& [line, breakpoint] : list_breakpoint) {
			const unsigned int saved = line + breakpoint.m_offset;
			if (breakpoint.m_offset != 0 && !ToggleBreakpointInDB(module, saved, breakpoint.m_condition))
				return false;
			moduleBreakpointsNew[saved] = ibBreakpoint{ 0, breakpoint.m_condition };   // the one the store kept, the last
		}

		list_breakpoint = std::move(moduleBreakpointsNew);
	}

	// THE MODULE'S LENGTH IS THE TEXT SAVED (line_count), not one worked out from the offsets map: the map knows where
	// the committed lines went, not the lines added after the last of them — and in a server's client, where nobody
	// edits, it never moved at all, so a module kept the length it was loaded with and every line past it was refused
	// as "the running application does not have this line" (2026-10-14).
	auto module_offset_iterator = std::find_if(m_listOffsetBreakpoint.begin(), m_listOffsetBreakpoint.end(),
		[&strModuleName](const auto& pair) { return stringUtils::IsSameAs(pair.first, strModuleName); });

	InitializeModule(module_offset_iterator != m_listOffsetBreakpoint.end() ? module_offset_iterator->first : strModuleName,
		line_count);
	return true;
}

void ibDebuggerClient::RemoveModule(const ibString& strModuleName)
{
	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
	auto breakpoint_iterator = std::find_if(m_listBreakpoint.begin(), m_listBreakpoint.end(),
		[&strModuleName](const auto& pair) { return stringUtils::IsSameAs(pair.first, strModuleName); });
	if (breakpoint_iterator != m_listBreakpoint.end())
		m_listBreakpoint[breakpoint_iterator->first].clear();

	auto module_offset_iterator = std::find_if(m_listOffsetBreakpoint.begin(), m_listOffsetBreakpoint.end(),
		[&strModuleName](const auto& pair) { return stringUtils::IsSameAs(pair.first, strModuleName); });
	if (module_offset_iterator != m_listOffsetBreakpoint.end())
		m_listOffsetBreakpoint[module_offset_iterator->first].clear();
}

std::map<unsigned int, int>::iterator ibDebuggerClient::ResolveOriginalLine(
	std::map<unsigned int, int>& list_module_offset, unsigned int line) const
{
	unsigned int startLine = line; int locOffsetPrev = 0, locOffsetCurr = 0;
	for (auto it = list_module_offset.begin(); it != list_module_offset.end(); it++) {
		if (it->second < 0 && (int)it->first < -it->second) { locOffsetPrev = it->second; continue; }
		locOffsetCurr = it->second;
		if ((it->first + locOffsetPrev) <= line && (it->first + locOffsetCurr) >= line) { startLine = it->first; break; }
		locOffsetPrev = it->second;
	}
	return list_module_offset.find(startLine);
}

// 🛑⭐⭐ THE REASON GOES TO WHOEVER ASKED, and it used to go to a MODAL BOX instead.
//
// A breakpoint on a line the running application does not have is a refusal with a real cause —
// the module was edited and not applied, so the runtime's copy has different lines. That cause was
// shown as `wxMessageBox` from inside the engine, which is wrong three times over: backend.dll is
// GUI-free by rule; a modal blocks the studio until a person clicks it; and a caller that is not
// a person — an assistant over MCP — got back a bare `false` and had to guess, while the sentence
// explaining it stood on somebody else's screen (measured 2026-09-02: the box appeared in front of
// Max, the tool answered "the debugger did not accept it", and the two never met).
//
// Now the sentence travels with the answer and the caller decides what to do with it: the code
// editor shows it, the tool returns it.
bool ibDebuggerClient::ToggleBreakpoint(const ibString& strModuleName, unsigned int line,
	ibString* refusal, const ibString& condition)
{
	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
	std::map<unsigned int, int>& list_module_offset = m_listOffsetBreakpoint[strModuleName];
	std::map<unsigned int, int>::iterator itOffset = ResolveOriginalLine(list_module_offset, line);
	if (itOffset == list_module_offset.end() || line != (itOffset->first + itOffset->second)) {

		const ibString said =
			_("The running application does not have this line: the module has been edited "
			  "and not applied, so its copy is a different text. Apply the application, "
			  "or set the breakpoint on a line both copies share.");

		// ⭐ AND WHEN NOBODY ASKED FOR THE REASON, IT GOES OUT THE STANDARD DOOR — the platform's own
		// `Message`, which already knows how to reach whoever is on the other side: it asks the
		// SESSION for its frame, and a web client's frame queues while a desktop one shows
		// (systemManagerFunc.cpp). Reaching for the frame here would be that same code written a
		// second time, minus the eval-mode guard that keeps autocomplete from talking out loud
		// (Max, 2026-09-02: *"the standard message function knows how to deliver to the client"*).
		if (refusal != nullptr)
			*refusal = said;
		else
			ibValueSystemFunction::Message(said, ibStatusMessage::ibStatusMessage_Error);

		return false;
	}
	std::map<unsigned int, ibBreakpoint>& list_breakpoint = m_listBreakpoint[strModuleName];
	auto breakpoint_iterator = list_breakpoint.find(itOffset->first);
	const unsigned int currLine = itOffset->first;
	const int offset = breakpoint_iterator != list_breakpoint.end() ? breakpoint_iterator->second.m_offset : itOffset->second;

	// Already there, with this very condition: nothing to write and nothing to tell the runtime.
	if (breakpoint_iterator != list_breakpoint.end() && breakpoint_iterator->second.m_condition == condition)
		return true;

	// A NEW BREAKPOINT, OR THE SAME ONE WITH ANOTHER CONDITION - one row and one message either way: the
	// store upserts by (module, line), and the runtime keeps one condition per line, the last it was sent.
	if (!ToggleBreakpointInDB(strModuleName, currLine, condition))
		return false;

	list_breakpoint[currLine] = ibBreakpoint{ offset, condition };

	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_ToggleBreakpoint);
	commandChannel.w_stringZ(strModuleName);
	commandChannel.w_u32(currLine);
	commandChannel.w_s32(offset);
	commandChannel.w_stringZ(condition);
	SendCommand(commandChannel.pointer(), commandChannel.size());

	return true;
}

bool ibDebuggerClient::RemoveBreakpoint(const ibString& strModuleName, unsigned int line)
{
	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
	std::map<unsigned int, int>& list_module_offset = m_listOffsetBreakpoint[strModuleName];
	std::map<unsigned int, int>::iterator itOffset = ResolveOriginalLine(list_module_offset, line);
	if (itOffset == list_module_offset.end())
		return false;
	std::map<unsigned int, ibBreakpoint>& list_breakpoint = m_listBreakpoint[strModuleName];
	auto breakpoint_iterator = list_breakpoint.find(itOffset->first);
	unsigned int currLine = itOffset->first;
	if (breakpoint_iterator != list_breakpoint.end()) {
		if (RemoveBreakpointInDB(strModuleName, currLine)) {
			list_breakpoint.erase(breakpoint_iterator);
			ibWriterMemory commandChannel;
			commandChannel.w_u16(CommandId_RemoveBreakpoint);
			commandChannel.w_stringZ(strModuleName);
			commandChannel.w_u32(currLine);
			SendCommand(commandChannel.pointer(), commandChannel.size());
		}
		else {
			return false;
		}
	}
	return true;
}

#include "backend/backend_mainFrame.h"

// 🛑 THE SAME LEFTOVER, ONE FLOOR ALONG — and this one showed a person a C++ SIGNATURE. "Error in :
// void ibDebuggerClient::RemoveAllBreakpoint()", in a modal box: untranslatable, telling the reader
// nothing they can act on, and blocking the window until it is clicked. Whoever it was written for
// was reading a debugger's own source, not using the product.
//
// It says what failed and what that means for them, through the standard door, and the outcome
// comes back to the caller instead of only to a screen.
bool ibDebuggerClient::RemoveAllBreakpoint(ibString* refusal)
{
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_DeleteAllBreakpoints);
	SendCommand(commandChannel.pointer(), commandChannel.size());

	if (RemoveAllBreakpointInDB()) {
		{
			std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
			m_listBreakpoint.clear();
		}
		if (auto* frame = ibSession::CurrentFrame())
			frame->RefreshFrame();
		return true;
	}

	const ibString said =
		_("The breakpoints could not be cleared: the store they are kept in did not accept the "
		  "change. They are still set, and the running application still has them.");

	if (refusal != nullptr)
		*refusal = said;
	else
		ibValueSystemFunction::Message(said, ibStatusMessage::ibStatusMessage_Error);

	return false;
}

#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
void ibDebuggerClient::AddExpression(const ibString& strExpression, unsigned long long id, const ibString& asker)
#else
void ibDebuggerClient::AddExpression(const ibString& strExpression, unsigned int id, const ibString& asker)
#endif
{
	ibWriterMemory commandChannel;

	commandChannel.w_u16(CommandId_AddExpression);
	{
		std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
		// ⭐⭐ WHICH STOP THIS IS ABOUT — the session that parked, as the loop-entry packet named it and this
		// end has kept it since. Every step already says it (Continue / StepInto / …); an evaluation is a
		// question about the same stop and has to say it too, or the far end works the answer out in whichever
		// session happens to be first in its queue. See ParkedSession in debugServer.cpp.
		commandChannel.w_stringZ(m_currentSessionGuid);
		// WHO ASKED — written here, echoed back with the answer, read by nobody in between.
		commandChannel.w_stringZ(asker);
		commandChannel.w_stringZ(strExpression);
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
		commandChannel.w_u64(id);
#else
		commandChannel.w_u32(id);
#endif

		SendCommand(commandChannel.pointer(), commandChannel.size());
	}

	//set expression in map
	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
	m_listExpression.insert_or_assign(id, ibWatchedExpression{ asker, strExpression });
}

#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
void ibDebuggerClient::ExpandExpression(const ibString& strExpression, unsigned long long id, const ibString& asker)
#else
void ibDebuggerClient::ExpandExpression(const ibString& strExpression, unsigned int id, const ibString& asker)
#endif
{
	std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
	ibWriterMemory commandChannel;

	commandChannel.w_u16(CommandId_ExpandExpression);
	commandChannel.w_stringZ(m_currentSessionGuid);   // which stop — see AddExpression
	commandChannel.w_stringZ(asker);   // see AddExpression
	commandChannel.w_stringZ(strExpression);
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
	commandChannel.w_u64(id);
#else 
	commandChannel.w_u32(id);
#endif 

	SendCommand(commandChannel.pointer(), commandChannel.size());
}

#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
void ibDebuggerClient::RemoveExpression(unsigned long long id)
#else
void ibDebuggerClient::RemoveExpression(unsigned int id)
#endif 
{
	ibWriterMemory commandChannel;

	commandChannel.w_u16(CommandId_RemoveExpression);
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
	commandChannel.w_u64(id);
#else 
	commandChannel.w_u32(id);
#endif 

	SendCommand(commandChannel.pointer(), commandChannel.size());

	//delete expression from map
	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
	m_listExpression.erase(id);
}

void ibDebuggerClient::SetLevelStack(unsigned int level)
{
	if (ibDebuggerClient::IsEnterLoop()) {
		std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_SetStack);
		commandChannel.w_stringZ(m_currentSessionGuid);   // which stop — see AddExpression
		commandChannel.w_u32(level);
		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
}

void ibDebuggerClient::EvaluateToolTip(const ibString& strFileName, const ibString& strModuleName, const ibString& strExpression)
{
	if (ibDebuggerClient::IsEnterLoop()) {
		std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_EvalToolTip);
		commandChannel.w_stringZ(m_currentSessionGuid);   // which stop — see AddExpression
		commandChannel.w_stringZ(strFileName);
		commandChannel.w_stringZ(strModuleName);
		commandChannel.w_stringZ(strExpression);
		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
}

// ⭐⭐ AND IT RUNS AS THE PERSON WHO GAVE ACCESS — their session, their rights, their data, their
// open forms (Max, 2026-09-02). That is the whole advantage: the situation being investigated is
// reproduced where it actually happens, not in a copy that behaves nearly the same. What makes it
// safe to do that in somebody's live session is the other half — the transaction the far end wraps
// it in, which is rolled back whatever the code does.
void ibDebuggerClient::RunSandbox(const ibString& code)
{
	if (ibDebuggerClient::IsEnterLoop()) {
		std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_RunSandbox);
		commandChannel.w_stringZ(m_currentSessionGuid);   // which stop — see AddExpression
		commandChannel.w_stringZ(code);
		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
}

// ⭐⭐ AND THIS ONE IS NOT GUARDED BY IsEnterLoop, which every command above it is. Those speak to a
// PARKED runtime — there is no stack to read and no session to evaluate in while it runs. What the person
// sees, though, was sent to them already, and it is worth asking while they are looking at the wrong list,
// not at a breakpoint.
void ibDebuggerClient::RequestCaptureFrame(const ibString& reason)
{
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_CaptureFrame);
	commandChannel.w_stringZ(reason);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

// ⭐⭐ PUTTING DATA IN, AND NOT GUARDED BY IsEnterLoop EITHER — for the same reason the frame is
// not. A sandbox needs the stop because it borrows the parked session's frame and connection; a fill
// asks for a background job in a session of its own, which a running application can start whenever.
//
// ⭐ AND IT TRAVELS THIS WAY BECAUSE THE RUNTIME IS OVER THERE. The MCP server is in the studio,
// and a studio builds no runtime for any session (ibSession::EnsureRoot returns early on
// StudioMode) — so the work cannot be done on this side at all, only asked for.
void ibDebuggerClient::StartJob(const ibJobRunRequest& request)
{
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_JobStart);
	request.Write(commandChannel);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerClient::AskJobStatus(const ibString& token)
{
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_JobStatus);
	commandChannel.w_stringZ(token);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerClient::CancelJob(const ibString& token)
{
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_JobCancel);
	commandChannel.w_stringZ(token);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

// ⭐⭐ AND READING A REPORT GOES THE SAME WAY, for a reason of rights rather than of plumbing: the
// studio does not work with data. What is sent is a SCHEMA — which is why the caller may send one
// that exists nowhere — and no breakpoint is needed, because what happens over there is a rented
// read on a connection of its own.
void ibDebuggerClient::RequestCompose(const ibMemoryBuffer& request)
{
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_Compose);
	commandChannel.w_u32((unsigned int)request.GetDataLen());
	if (request.GetDataLen() > 0)
		commandChannel.w(request.GetData(), (std::uint32_t)request.GetDataLen());
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerClient::StartProfile()
{
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_ProfileStart);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerClient::StopProfile()
{
	ibWriterMemory commandChannel;
	commandChannel.w_u16(CommandId_ProfileStop);
	SendCommand(commandChannel.pointer(), commandChannel.size());
}

void ibDebuggerClient::EvaluateAutocomplete(const ibString& strFileName, const ibString& strModuleName, const ibString& strExpression, const ibString& keyWord, int currline)
{
	if (ibDebuggerClient::IsEnterLoop()) {
		std::lock_guard<std::recursive_mutex> lock(m_connectionsMutex);
		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_EvalAutocomplete);
		commandChannel.w_stringZ(m_currentSessionGuid);   // which stop — see AddExpression
		commandChannel.w_stringZ(strFileName);
		commandChannel.w_stringZ(strModuleName);
		commandChannel.w_stringZ(strExpression);
		commandChannel.w_stringZ(keyWord);
		commandChannel.w_s32(currline);
		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
}

std::map<unsigned int, ibString> ibDebuggerClient::GetDebugList(const ibString& strModuleName)
{
	std::map<unsigned int, ibString> listBreakpoint;
	std::lock_guard<std::recursive_mutex> lock(m_breakpointsMutex);
	if (auto* breakpoints = FindModuleLines(m_listBreakpoint, strModuleName))
		for (const auto& breakpoint : *breakpoints)
			listBreakpoint[breakpoint.first + breakpoint.second.m_offset] = breakpoint.second.m_condition;
	return listBreakpoint;
}

////////////////////////////////////////////////////////////////////////////////////////////////////

ibDebuggerClient::ibDebuggerClientConnection::~ibDebuggerClientConnection()
{
	// The socket first: it goes by the client's I/O thread, which outlives no connection still in the list.
	CloseConnection();

	if (debugClient != nullptr)
		debugClient->DeleteConnection(this);
}

bool ibDebuggerClient::ibDebuggerClientConnection::IsConnected() const
{
	std::lock_guard<std::mutex> lock(m_socketMutex);
	return m_socketClient != nullptr && !m_commandQueue->IsStopped();
}

std::shared_ptr<ibDebugCommandQueue> ibDebuggerClient::ibDebuggerClientConnection::OpenConnection()
{
	const std::shared_ptr<ibDebugCommandQueue> commandQueue = std::make_shared<ibDebugCommandQueue>();
	// The runtime speaks binary (debugServer.cpp); a text message is nobody's command.
	const std::shared_ptr<ibWebSocketClient> socketClient = std::make_shared<ibWebSocketClient>(ms_debugClient->m_ioThreads, nullptr,
		nullptr,
		[commandQueue](std::string payload) {
			commandQueue->Push(std::move(payload));
		},
		[commandQueue](const std::string& reason) {
			commandQueue->Stop(reason);
		});
	{
		std::lock_guard<std::mutex> lock(m_socketMutex);
		m_socketClient = socketClient;
		m_commandQueue = commandQueue;
	}
	socketClient->Open(std::string(m_hostName.utf8_str()), m_port, "/debugger");
	return commandQueue;
}

void ibDebuggerClient::ibDebuggerClientConnection::CloseConnection()
{
	std::shared_ptr<ibWebSocketClient> socketClient;
	{
		std::lock_guard<std::mutex> lock(m_socketMutex);
		socketClient.swap(m_socketClient);
		m_commandQueue.reset();
	}
	if (socketClient != nullptr)
		socketClient->Close();
}

void ibDebuggerClient::ibDebuggerClientConnection::AttachConnection()
{
	if (m_verifiedConnection && m_connectionType == ConnectionType::ConnectionType_Scanner) {

		m_connectionType = ConnectionType::ConnectionType_Debugger;

		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_StartSession);
		SendCommand(commandChannel.pointer(), commandChannel.size());

		// Send the start event message to the UI.
		ms_debugClient->CallAfter(&ibDebuggerClient::ibDebuggerClientAdapter::OnSessionStart);
	}
}

void ibDebuggerClient::ibDebuggerClientConnection::DetachConnection(bool kill)
{
	if (m_connectionType == ConnectionType::ConnectionType_Debugger) {

		// 🔎 THIS END ASKED FOR IT — the only detach that is somebody's decision rather than a loop
		// running out of reasons to go on. Written down so the journal can tell the two apart: a line
		// here means the Debug menu, `app_run restart` or an apply of the application ended the
		// session; no line here, and the session ended by itself.
		ibJournalInfo(ibT("debugger"),
			ibT("debug client: detaching because this process asked to (%s)"),
			kill ? ibT("stop the program") : ibT("stop debugging"));

		m_connectionType = ConnectionType::ConnectionType_Scanner;

		ibWriterMemory commandChannel;
		commandChannel.w_u16(kill ? CommandId_Destroy : CommandId_Detach);
		SendCommand(commandChannel.pointer(), commandChannel.size());

		// From the caller's thread, while the connection's own thread may be closing it too — the command above
		// goes out before the socket does.
		CloseConnection();

		m_verifiedConnection = false;

		// Told last, once this connection no longer counts as one - see the bottom of EntryClient.
		ms_debugClient->CallAfter(&ibDebuggerClient::ibDebuggerClientAdapter::OnSessionEnd);
	}
}

void ibDebuggerClient::ibDebuggerClientConnection::Entry()
{
	// Detached: nobody joins this thread, and the connection goes with it — out of the list on its way (the destructor).
	const std::unique_ptr<ibDebuggerClientConnection> connection(this);

	// An escape ends the connection, not the process — out of a std::thread it would terminate it.
	try {
		EntryClient();
	}
	catch (...) {
		ibJournalError(ibT("debugger"), ibT("debug client: the connection's thread left by an exception"));
	}
}

void ibDebuggerClient::ibDebuggerClientConnection::EntryClient()
{
	// step wait connect  
	m_number_connection_attempts = 0;

	while (!m_stop) {

		if (ms_debugClient == nullptr || m_number_connection_attempts > ms_debugClient->m_numberOfConnectionAttempts) {
			m_number_connection_attempts = -1;
			break;
		}

		// A socket for each try, and its queue with it.
		const std::shared_ptr<ibDebugCommandQueue> commandQueue = OpenConnection();

		///////////////////////////////////////////////////////////////////////
		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_VerifyConnection);
		SendCommand(commandChannel.pointer(), commandChannel.size());
		///////////////////////////////////////////////////////////////////////

		// CONNECTED IS ANSWERED, not dialled: the runtime answers the verification on a socket it took, and a port
		// with no runtime behind it, or with one another studio is on (debugServer.cpp, AcceptConnection), lets
		// the socket go having said nothing.
		bool connected = false;
		bool sessionEnded = false;   // said to the UI at the bottom of this pass, see there

		std::string command;

		while (!m_verifiedConnection && !m_stop) {
			if (commandQueue->Pop(command, waitDebuggerTimeout)) {
				connected = true;
				if (!command.empty()) {
					const unsigned int length = static_cast<unsigned int>(command.size());
#if _USE_NET_COMPRESSOR == 1
					BYTE* dest = nullptr; unsigned int dest_sz = 0;
					_decompressLZ(&dest, &dest_sz, command.data(), length);
					RecvCommand(dest, dest_sz); free(dest);
#else
					RecvCommand(command.data(), length);
#endif
				}
			}
			else if (commandQueue->IsStopped())
				break;
		}

		if (!m_stop && connected) {

			if (m_verifiedConnection && m_connectionType == ConnectionType::ConnectionType_Debugger) {
				ibWriterMemory startSessionChannel;
				startSessionChannel.w_u16(CommandId_StartSession);
				SendCommand(startSessionChannel.pointer(), startSessionChannel.size());
			}

			if (m_verifiedConnection) {

				ms_debugClient->m_connectionSuccess = true;
				ms_debugClient->m_numberOfConnectionAttempts = numberOfConnectionAttempts;

				if (m_connectionType == ConnectionType::ConnectionType_Debugger) {
					// Send the start event message to the UI.
					ms_debugClient->CallAfter(&ibDebuggerClient::ibDebuggerClientAdapter::OnSessionStart);
				}

				// 🔎 WHY THE SESSION ENDED — the word this loop leaves by, printed once below.
				//
				// Every exit here is a detach the person at the studio sees as "the debugger fell off",
				// and from outside they all looked the same: the loop ended, the socket was closed, the
				// Debug menu went dark, and nothing said which of the six doors it left by. That is the
				// one question a log could answer and did not (Max, 2026-09-25: *"the connection is not
				// being killed — it detaches by itself"*), so the answer travels in a word and is
				// reported with the state the doors are judged on.
				const ibChar* leftBy = ibT("the socket closing - by this end (DetachConnection) or the far one");

				for (;;) {

					if (commandQueue->Pop(command, waitDebuggerTimeout)) {
						const unsigned int length = static_cast<unsigned int>(command.size());
						if (m_connectionType == ConnectionType::ConnectionType_Debugger && length > 0) {
							// 🛑 A FRAME THIS END CANNOT READ ENDS THE CONNECTION, NOT THE PROCESS. The reader
							// refuses a chunk whose declared size is larger than what arrived (core/memory/memoryStream.cpp),
							// and that refusal travels up here - on a worker thread, where an escaping exception
							// takes the whole studio down with it. It did, on 2026-09-23, while the studio
							// was debugging: two asserts in the journal and an access violation inside memcpy a
							// second later, from a thread whose entire record was those two lines.
							//
							// What a bad frame means is that this end and the far end no longer agree about the
							// wire, and the only honest thing left is to stop reading it.
							try {
#if _USE_NET_COMPRESSOR == 1
								BYTE* dest = nullptr; unsigned int dest_sz = 0;
								_decompressLZ(&dest, &dest_sz, command.data(), length);
								RecvCommand(dest, dest_sz); free(dest);
#else
								RecvCommand(command.data(), length);
#endif
							}
							catch (const ibCoreException& err) {
								ibJournalError(ibT("debugger"),
									ibT("debug client: a frame of %u bytes could not be read, closing the connection: %s"),
									length, err.GetErrorDescription());
								leftBy = ibT("a frame this end could not read");
								break;
							}
						}
					}
					else if (commandQueue->IsStopped()) {
						if (!commandQueue->GetReason().empty())
							leftBy = ibT("the socket dropping");
						break;
					}

					if (m_stop) {
						leftBy = ibT("this thread was told to stop");
						break;
					}
				}

				// 🔎 THE ONE LINE THAT NAMES THE DOOR — with why the socket went, when it did not simply close: a
				// connection that DIED says so here. Read it against the enterprise journal's own line for the same
				// moment — whichever end printed first is the end that ended the session.
				const std::string reason = commandQueue->GetReason();
				ibJournalInfo(ibT("debugger"),
					ibT("debug client: the read loop gave up on %s - %s, type=%d"),
					leftBy, reason.empty() ? ibString(ibT("no fault")) : ibString::FromUTF8(reason),
					static_cast<int>(m_connectionType));

				if (ms_debugClient != nullptr && m_connectionType == ConnectionType::ConnectionType_Debugger)
					sessionEnded = true;
			}

			m_number_connection_attempts = 0;
		}

		// The far end has gone (or this thread was told to stop) — and DetachConnection may be closing
		// the same socket right now, from another thread.
		CloseConnection();

		if (!connected) m_number_connection_attempts++;

		if (m_connectionType != ConnectionType::ConnectionType_Unknown)
			m_connectionType = ConnectionType::ConnectionType_Scanner;

		m_verifiedConnection = false;

		// ⭐ THE UI HEARS "THE SESSION ENDED" ONLY NOW - with the socket closed and this connection a scanner
		// again. It used to be told from inside the read loop, before either, so the window asked
		// HasConnections while this one still answered "connected" and left the Debug menu lit with
		// nothing attached (2026-09-11).
		if (sessionEnded && ms_debugClient != nullptr)
			ms_debugClient->CallAfter(&ibDebuggerClient::ibDebuggerClientAdapter::OnSessionEnd);
	}

	m_number_connection_attempts = -1;

	CloseConnection();
}

void ibDebuggerClient::ibDebuggerClientConnection::RecvCommand(void* pointer, unsigned int length)
{
	ibReaderMemory commandReader(pointer, length);
	ibASSERT(ms_debugClient != nullptr);
	std::uint16_t commandFromServer = commandReader.r_u16();

	// 🔎 WHAT ARRIVED, IN ORDER — the last frames before a detach are the ones worth seeing, and the
	// chain of `if`s below drops a command it does not know without a word.
	ibJournalInfo(ibT("debugger.wire"),
		ibT("debug client <- command %d of %u bytes, type=%d"),
		static_cast<int>(commandFromServer), length, static_cast<int>(m_connectionType));

	if (commandFromServer == CommandId_VerifyConnection) {

		commandReader.r_stringZ(m_applicationGuid);
		commandReader.r_stringZ(m_md5Hash);
		commandReader.r_stringZ(m_userName);
		commandReader.r_stringZ(m_compName);
		ibString lockFile;
		commandReader.r_stringZ(lockFile);

		// Against the application that owns this debugger — down the chain: this is a connection's own
		// thread, with no session to ask "the current one" through.
		//
		// ⭐ …AND THE BASE IT RUNS OVER. A copy of a base is the same application, id and all: a studio over the test copy took
		// the application of the working one beside it for its own, and what it ran, committed and stopped went there
		// (2026-12-30). A base is the one its lock file is - every process of it opens that file. Asked where the file can be
		// looked at, on this computer.
		const ibMetaDataApplicationBase* const ours = debugClient->GetMetaData();
		const ibApplicationInstance* const base = ours->GetApplicationInstance();
		std::error_code error;
		const bool sameBase = m_compName != base->GetComputerName()
			|| std::filesystem::equivalent(ibPathOf(lockFile), ibPathOf(base->ResolveLockFile()), error) || error;
		m_verifiedConnection = sameBase && ours->GetApplicationGuid() == ibGuid(m_applicationGuid);

		if (m_verifiedConnection && m_connectionType == ConnectionType::ConnectionType_Waiter)
			m_connectionType = ConnectionType::ConnectionType_Debugger;
		else if (m_verifiedConnection && m_connectionType == ConnectionType::ConnectionType_Scanner)
			m_connectionType = ConnectionType::ConnectionType_Scanner;
		else {
			// 🔎 ANSWERING "UNKNOWN" IS ITSELF A DETACH — the far end disconnects on purpose when it
			// reads this (debugServer.cpp, CommandId_SetConnectionType), so the reason it is being
			// said belongs in the journal next to it.
			ibJournalWarning(ibT("debugger"),
				ibT("debug client: answering 'unknown' to %s - %s (application over there %s, ours %s)"),
				m_hostName, m_verifiedConnection
					? ibT("this connection is neither a waiter nor a scanner")
					: sameBase ? ibT("it runs a different application") : ibT("it runs another copy of the base"),
				m_applicationGuid, ours->GetApplicationGuid().str());

			m_connectionType = ConnectionType::ConnectionType_Unknown;
		}

		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_SetConnectionType);
		commandChannel.w_u16(static_cast<std::uint16_t>(m_connectionType));   // as the server writes it and reads it

		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
	else if (commandFromServer == CommandId_SetConnectionType) {
		m_connectionType = static_cast<ConnectionType>(commandReader.r_u16());
	}
	else if (commandFromServer == CommandId_GetArrayBreakpoint) {
		// EVERYTHING WATCHED, REGISTERED AGAIN — and in the same words AddExpression uses, the asker
		// first. 🛑 The name was left out here, so the runtime read the expression's text as the asker
		// and the id's bytes as the expression, then asked for an id past the end of the frame: an
		// exception on its connection thread, which is the thread the whole debug session lives on.
		std::lock_guard<std::recursive_mutex> lock(ms_debugClient->m_breakpointsMutex);
		for (const auto& watched : ms_debugClient->m_listExpression) {
			ibWriterMemory commandChannel;
			commandChannel.w_u16(CommandId_AddExpression);
			// Re-registering is about no stop in particular — the name is empty here, and an empty name
			// means "whoever is parked", which is what a registration wants.
			commandChannel.w_stringZ(ibEmptyString);
			commandChannel.w_stringZ(watched.second.m_asker);
			commandChannel.w_stringZ(watched.second.m_expression);
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
			commandChannel.w_u64(watched.first);
#else
			commandChannel.w_u32(watched.first);
#endif
			SendCommand(commandChannel.pointer(), commandChannel.size());
		}

		ibWriterMemory commandChannel;
		commandChannel.w_u16(CommandId_SetArrayBreakpoint);
		commandChannel.w_u32(ms_debugClient->m_listBreakpoint.size());

		//send breakpoints 
		for (const auto& breakpoint : ms_debugClient->m_listBreakpoint) {

			commandChannel.w_u32(breakpoint.second.size());
			commandChannel.w_stringZ(breakpoint.first);

			for (const auto& line : breakpoint.second) {
				commandChannel.w_u32(line.first);
				commandChannel.w_stringZ(line.second.m_condition);
			}
		}

		SendCommand(commandChannel.pointer(), commandChannel.size());
	}
	else if (commandFromServer == CommandId_EnterLoop) {

		// New first field: sessionGuid (which session of a server of many
		// hit the breakpoint). In a file base this is its thin client's
		// session's guid; on a server one of its clients' sessions.
		ibString sessionGuid;     commandReader.r_stringZ(sessionGuid);
		ibString strFileName;     commandReader.r_stringZ(strFileName);
		ibString strModuleName;   commandReader.r_stringZ(strModuleName);

		ibDebugLineData data;
		data.m_sessionGuid = sessionGuid;
		data.m_fileName = strFileName;
		data.m_moduleName = strModuleName;
		data.m_line = ms_debugClient->GetLineOffset(strModuleName, commandReader.r_s32());

		// THE STOP PARKED — on this connection, in that session, under the lock the list is under; the listeners are
		// told with it let go.
		{
			std::lock_guard<std::recursive_mutex> lock(ms_debugClient->m_connectionsMutex);
			ms_debugClient->m_activeSocket = this;
			ms_debugClient->m_currentSessionGuid = sessionGuid;
		}
		ms_debugClient->m_enterLoop = true;

		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnEnterLoop, data
		);
	}
	else if (commandFromServer == CommandId_LeaveLoop) {

		ms_debugClient->m_enterLoop = false;
		{
			std::lock_guard<std::recursive_mutex> lock(ms_debugClient->m_connectionsMutex);
			ms_debugClient->m_activeSocket = nullptr;
		}

		ibString sessionGuid;          commandReader.r_stringZ(sessionGuid);
		const ibString& strFileName    = commandReader.r_stringZ();
		const ibString& strModuleName  = commandReader.r_stringZ();

		ibDebugLineData data;

		data.m_sessionGuid = sessionGuid;
		data.m_fileName = strFileName;
		data.m_moduleName = strModuleName;
		data.m_line = ms_debugClient->GetLineOffset(strModuleName, commandReader.r_s32());

		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnLeaveLoop, data
		);
	}
	else if (commandFromServer == CommandId_EvalToolTip) {

		ibString strFileName, strModuleName, strExpression, resultStr;
		commandReader.r_stringZ(strFileName);
		commandReader.r_stringZ(strModuleName);
		commandReader.r_stringZ(strExpression);
		commandReader.r_stringZ(resultStr);

		if (ms_debugClient->IsEnterLoop()) {
			ibDebugExpressionData data;
			data.m_fileName = strFileName;
			data.m_moduleName = strModuleName;
			data.m_expression = strExpression;
			ms_debugClient->CallAfter(
				&ibDebuggerClient::ibDebuggerClientAdapter::OnSetToolTip, data, resultStr
			);
		}
	}
	else if (commandFromServer == CommandId_EvalMessage) {

		ibString message;
		commandReader.r_stringZ(message);

		const MessageType type = (MessageType)commandReader.r_u16();

		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnEvalMessage, message, type
		);
	}
	else if (commandFromServer == CommandId_RunSandbox) {

		const bool ran = commandReader.r_u8() != 0;

		ibString answer, json;
		commandReader.r_stringZ(answer);
		commandReader.r_stringZ(json);

		const long long microseconds = commandReader.r_u64();

		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnSandboxResult, ran, answer, json, microseconds
		);
	}
	// The three fill requests answer with one shape — see debugDefs.h. `commandFromServer` is
	// carried through as `which` so a waiter can tell an answer to its own request from an answer
	// to somebody else's.
	else if (commandFromServer == CommandId_JobStart ||
	         commandFromServer == CommandId_JobStatus ||
	         commandFromServer == CommandId_JobCancel) {

		ibJobRunByteCodeState state;
		state.Read(commandReader);

		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnJobState,
			(unsigned int)commandFromServer, state
		);
	}
	// The two answered with a node — see WriteNodeAnswer at the far end.
	else if (commandFromServer == CommandId_Compose || commandFromServer == CommandId_CaptureFrame) {

		const bool answered = commandReader.r_u8() != 0;

		ibString refusal;
		commandReader.r_stringZ(refusal);

		// LENGTH FIRST, THEN THE BYTES: what comes back is a blob whose size only the sender knows.
		// (Named apart from the enclosing `length` parameter: a shadow here would be read as the
		// packet's length by anybody skimming.)
		const unsigned int payloadLength = commandReader.r_u32();

		ibMemoryBuffer answer;
		if (payloadLength > 0) {
			answer.SetBufSize(payloadLength);
			commandReader.r(answer.GetWriteBuf(payloadLength), payloadLength);
			answer.SetDataLen(payloadLength);
		}

		ms_debugClient->CallAfter(
			commandFromServer == CommandId_Compose
				? &ibDebuggerClient::ibDebuggerClientAdapter::OnComposed
				: &ibDebuggerClient::ibDebuggerClientAdapter::OnFrameCaptured,
			answered, refusal, answer
		);
	}
	else if (commandFromServer == CommandId_ProfileStop) {

		const bool measured = commandReader.r_u8() != 0;
		ibProfileData profile;
		profile.Read(commandReader);

		ms_debugClient->CallAfter(&ibDebuggerClient::ibDebuggerClientAdapter::OnProfile, measured, profile);
	}
	else if (commandFromServer == CommandId_EvalAutocomplete) {

		ibString strFileName, strModuleName, strExpression, strKeyWord;

		commandReader.r_stringZ(strFileName);
		commandReader.r_stringZ(strModuleName);
		commandReader.r_stringZ(strExpression);
		commandReader.r_stringZ(strKeyWord);

		const int currPos = commandReader.r_s32();

		ibDebugAutoCompleteData debugAutocompleteData;

		debugAutocompleteData.m_fileName = strFileName;
		debugAutocompleteData.m_moduleName = strModuleName;
		debugAutocompleteData.m_expression = strExpression;
		debugAutocompleteData.m_keyword = strKeyWord;
		debugAutocompleteData.m_currentPos = currPos;

		unsigned int nCountA = commandReader.r_u32();
		for (unsigned int i = 0; i < nCountA; i++) {
			const ibString& strAttributeName = commandReader.r_stringZ();
			debugAutocompleteData.m_arrVar.push_back({ strAttributeName });
		}

		unsigned int nCountM = commandReader.r_u32();
		for (unsigned int i = 0; i < nCountM; i++) {
			const ibString& strMethodName = commandReader.r_stringZ();
			const ibString& strMethodDescription = commandReader.r_stringZ();
			const bool methodRet = commandReader.r_u8();
			debugAutocompleteData.m_arrMeth.push_back({
				strMethodName,
				strMethodDescription,
				methodRet
				}
			);
		}
		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnAutoComplete, debugAutocompleteData
		);
	}
	else if (commandFromServer == CommandId_SetExpressions) {
		ibString strAsker; commandReader.r_stringZ(strAsker);
		unsigned int countExpression = commandReader.r_u32(); ibWatchWindowData watchData;
		watchData.SetBridgeId(ibGuid(strAsker));
		for (unsigned int i = 0; i < countExpression; i++) {
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
			const std::uint64_t item = commandReader.r_u64();
#else 
			const std::uint64_t item = commandReader.r_u32();
#endif 
			ibString strExpression, strValue, strType;

			//expressions
			commandReader.r_stringZ(strExpression);
			commandReader.r_stringZ(strValue);
			commandReader.r_stringZ(strType);

			//set space 
			strValue.Replace(ibT("\n"), ibT(" "));

			//refresh child elements 
			unsigned int attributeCount = commandReader.r_u32();
			watchData.AddWatch(strExpression, strValue, strType, attributeCount > 0, item);
		}
		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnSetVariable, watchData
		);
	}
	else if (commandFromServer == CommandId_ExpandExpression) {
		ibString strAsker; commandReader.r_stringZ(strAsker);
#if _USE_64_BIT_POINT_IN_DEBUGGER == 1
		ibWatchWindowData watchData(commandReader.r_u64());
#else
		ibWatchWindowData watchData(commandReader.r_u32());
#endif
		watchData.SetBridgeId(ibGuid(strAsker));

		//generate event
		unsigned int attributeCount = commandReader.r_u32();
		for (unsigned int i = 0; i < attributeCount; i++) {
			ibString strName, strValue, strType;
			commandReader.r_stringZ(strName);
			commandReader.r_stringZ(strValue);
			commandReader.r_stringZ(strType);
			unsigned int attributeChildCount = commandReader.r_u32();
			watchData.AddWatch(strName, strValue, strType, attributeChildCount > 0);
		}
		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnSetExpanded, watchData
		);
	}
	else if (commandFromServer == CommandId_SetStack) {
		unsigned int count = commandReader.r_u32(); ibStackData stackData;
		for (unsigned int i = 0; i < count; i++) {
			const ibString& strModuleName = commandReader.r_stringZ();
			const ibString& strFullName = commandReader.r_stringZ();
			stackData.AppendStack(
				strModuleName, strFullName,
				ms_debugClient->GetLineOffset(strModuleName, commandReader.r_u32())
			);
		}
		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnSetStack, stackData
		);
	}
	else if (commandFromServer == CommandId_SetLocalVariables) {

		ibLocalWindowData locData;

		//generate event
		unsigned int attributeCount = commandReader.r_u32();
		for (unsigned int i = 0; i < attributeCount; i++) {
			// Server pre-filters temps from m_listLocals — every entry
			// reaching the wire is user-visible.
			ibString strName, strValue, strType;
			commandReader.r_stringZ(strName);
			commandReader.r_stringZ(strValue);
			commandReader.r_stringZ(strType);
			unsigned int attributeChildCount = commandReader.r_u32();
			locData.AddLocalVar(strName, strValue, strType, attributeChildCount > 0);
		}

		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnSetLocalVariable, locData
		);
	}
	else if (commandFromServer == CommandId_MessageFromServer) {

		ibString strFileName,
			strModuleName, strErrorMessage; unsigned int currLine;

		commandReader.r_stringZ(strFileName);
		commandReader.r_stringZ(strModuleName);
		currLine = commandReader.r_u32();
		commandReader.r_stringZ(strErrorMessage);

		ibDebugLineData debugData;

		debugData.m_fileName = strFileName;
		debugData.m_moduleName = strModuleName;
		debugData.m_line = ms_debugClient->GetLineOffset(strModuleName, currLine);

		ms_debugClient->CallAfter(
			&ibDebuggerClient::ibDebuggerClientAdapter::OnMessageFromServer, debugData, strErrorMessage
		);
	}

	ms_debugClient->RecvCommand(pointer, length);
}

void ibDebuggerClient::ibDebuggerClientConnection::SendCommand(void* pointer, unsigned int length)
{
	// ⭐ A COMMAND IS ONE MESSAGE, queued whole — the window's thread and this connection's may both send, and
	// neither splits the other's. The lock is held while it is queued, so the commands leave in the order the
	// journal prints them.
	std::lock_guard<std::mutex> lk(m_socketMutex);

	const bool sent = m_socketClient != nullptr && !m_commandQueue->IsStopped();
	if (sent) {
#if _USE_NET_COMPRESSOR == 1
		BYTE* dest = nullptr; unsigned int dest_sz = 0;
		_compressLZ(&dest, &dest_sz, pointer, length);
		m_socketClient->Send(dest, dest_sz);
		free(dest);
#else
		m_socketClient->Send(pointer, length);
#endif
	}

	// 🔎 WHO WROTE, AND WHETHER IT WENT OUT — the wire as this end sees it, one line per command.
	//
	// WHICH THREAD — the journal's own column says that. AND WHETHER IT WENT AT ALL: a command dropped because
	// the connection had no socket leaves the person pressing a key that does nothing — which is what "the
	// debugger fell off" looks like from the outside, before anything is closed.
	ibJournalIf {
		const std::uint16_t command = length >= sizeof(std::uint16_t) ? *static_cast<const std::uint16_t*>(pointer) : 0;
		ibJournalInfo(ibT("debugger.wire"),
			ibT("debug client -> command %d of %u bytes %s"),
			static_cast<int>(command), length,
			sent ? ibT("sent") : ibT("DROPPED - the connection has no socket"));
	}
}