#ifndef _backend_exception_h__
#define _backend_exception_h__

#include <exception>
#include <string>
#include <vector>

#include "backend_core.h"   // ibEvalMode — which kind of evaluation a session is inside
#include "core/compiler/codeDef.h"   // the error message numbers — the translator in the core raises them too

#include "backend/backend.h"
#include "core/core_exception.h"   // ibCoreException — the refusal this one is, and the one a handler that only tells catches

// Forward-declared rather than included: this is a wide header, and the failure
// RECORD (diagnostic.h) is only named here, never used by value.
enum class ibDiagnosticKind;

// A std::exception, and it took a crash to make that obvious. Nothing about this class needed
// the standard base — it carries its own description and every deliberate handler asks for it by
// name — but everything AROUND it assumes one: `catch (const std::exception&)` is what generic
// code writes at a boundary (a thread body, an event handler, a top-level guard), and a project
// exception that does not derive from it lands in `catch (...)`, where the message it carries has
// nowhere to go. That is how a session-registry thread died reporting "unknown exception" while
// holding the sentence "Object 'ConstantObject.Attribute3' is not exist".
//
// Deriving costs nothing at the throw sites (still thrown by value, caught by const reference)
// and changes no existing handler: every place that catches both already lists this class FIRST,
// which is the order C++ requires anyway — derived before base. What it buys is that the places
// that catch only the standard base now SEE the description instead of losing it.
//
// The description and what() are the core's refusal's (ibCoreException), which this one is.
class BACKEND_API ibBackendException : public ibCoreException {
protected:

	ibBackendException(const ibString& strErrorDescription);

public:

	// Thrown by value, caught by const reference. Virtual destructor keeps
	// polymorphic dynamic-cast/catch-by-base behaviour well-defined across
	// ibBackendRuntimeException / ibBackendInterruptException / ibBackendAccessException.
	virtual ~ibBackendException() = default;

	// THE ENGINE'S OWN REFUSAL — not the run's (ibBackendRuntimeException), not a family's of its own (a lock, a
	// session, a query, the database). A run that meets it places it and says it as any other.
	template <class... Args>
	[[noreturn]] static void Error(const ibString& format, const Args&... args) {
		throw ibBackendException(Format(format, args...));
	}

	// The format is translated, then filled; in an evaluation the message is one line. A code instead of
	// a format is its message's (codeDef.h).
	template <class... Args>
	static ibString Format(const ibString& format, const Args&... args) {
		ibString strErrorBuffer = ibString::Format(ibGetTranslation(format), args...);
		if (IsEvalMode())
			strErrorBuffer.Replace(ibT("\n"), ibT(" "));
		stringUtils::TrimAll(strErrorBuffer);
		return strErrorBuffer;
	}
	template <class... Args>
	static ibString Format(int codeError, const Args&... args) {
		return Format(GetErrorDesc(codeError), args...);
	}
	// A refusal's description goes in only where its message has a place for one: "Identifier expected" has none,
	// and the refusal hands its (empty) description all the same.
	static ibString Format(int codeError, const ibString& errorDesc);

	static ibString FindErrorCodeLine(const ibString& sBuffer, unsigned int currPos);

	static bool IsErrorOutputProcessing();

	// A failure leaving a run, whatever refused, said from the instruction it was met at (ibProcUnit::ExecuteFrame).
	static void ProcessError(const ibCoreException& err, const struct ibByteCode& byteCode, const struct ibByteUnit& error);
	// A refusal of the compiled text: said, and thrown as ibBackendCompileException.
	[[noreturn]] static void ProcessError(const ibString& strFileName,
		const ibString& strModuleName, const ibString& strDocPath,
		const unsigned int currPos, const unsigned int currLine,
		const ibString& strCodeLineError, const int codeError, const ibString& strErrorDesc // error code from compile module
	);

	// THE KIND of what runs now (backend_core.h)…
	static void SetEvalMode(ibEvalMode mode);
	static ibEvalMode GetEvalMode();
	// …whether it is an evaluation - a watch, the debugger's sandbox, a completion - and not the work itself…
	static bool IsEvalMode();

	// …and the one question the WRITE gates ask, and whatever would stay when the rest is taken back - a letter, a number given out
	// apart, a program started: it writes, and all of it is rolled back.
	static bool IsEvalSandbox();

	// …and the finer one, asked by the few places that ANSWER differently. `IsEvalMode()` still
	// holds here — completion is an evaluation like any other, so every gate that skips writes or
	// keeps the message pane quiet keeps working untouched. This only separates a watch from a
	// caret where their answers genuinely part. See eval_complete.
	static bool IsEvalComplete();

	// Saves the current eval-mode flag in ctor, restores it in dtor.
	// Use to wrap ibProcUnit::Evaluate so an inner throw doesn't leak
	// the flag onto the session.
	class ibEvalModeScope {
	public:
		// WHICH KIND this evaluation is — a watch by default, which is what eval mode has always
		// meant. The previous kind is restored on the way out, so a sandbox opened inside a watch
		// leaves the watch exactly as it found it.
		explicit ibEvalModeScope(ibEvalMode newMode = eval_watch)
			: m_previous(ibBackendException::GetEvalMode())
		{
			if (m_previous != newMode)
				ibBackendException::SetEvalMode(newMode);
		}

		~ibEvalModeScope() {
			if (ibBackendException::GetEvalMode() != m_previous)
				ibBackendException::SetEvalMode(m_previous);
		}

		ibEvalModeScope(const ibEvalModeScope&) = delete;
		ibEvalModeScope& operator=(const ibEvalModeScope&) = delete;

	private:
		const ibEvalMode m_previous;
	};

private:

	//error handling routines
	static const ibString& GetErrorDesc(int codeError);

	// Builds the diagnostic (see diagnostic.h), publishes it to whoever
	// subscribed, and returns the human-facing text ASSEMBLED FROM IT — the
	// text is a projection of the record, never the other way round.
	//
	// The kind is the caller's to state: a compile error means the text never
	// ran, a runtime one means it did, and no amount of looking at the message
	// tells them apart.
	static ibString ProcessExceptionError(const ibString& strFileName,
		const ibString& strModuleName, const ibString& strDocPath,
		const unsigned int currPos, const unsigned int currLine,
		const ibString& strCodeLineError, const int codeError, const ibString& strErrorDesc, // error code from compile module
		const ibDiagnosticKind kind
	);
};

#pragma region _exception_h_

// A FAILURE OF THE SCRIPT — of its text, or of its run: it carries the module and the 1-based line it happened at, put
// on it by the frame it happened in (ibProcUnit::ExecuteFrame); a compile's is born with it. It rides the rethrow, so
// the frames above see it placed. A refusal of any other kind has no line of its own: the run says it from where it
// met it (ibProcUnitState::m_errorPlace). Not placed = no run met it yet.
class BACKEND_API ibBackendScriptException : public ibBackendException {
protected:
	ibBackendScriptException(const ibString& strErrorDescription) : ibBackendException(strErrorDescription) {}
public:

	bool IsErrorPlaced() const { return m_errorLine != 0; }
	const ibString& GetErrorModule() const { return m_errorModule; }
	unsigned int GetErrorLine() const { return m_errorLine; }
	void SetErrorPlace(const ibString& module, unsigned int line) const {
		m_errorModule = module;
		m_errorLine   = line;
	}

private:

	mutable ibString     m_errorModule;
	mutable unsigned int m_errorLine = 0;
};

// THE TEXT WAS REFUSED BEFORE IT RAN. A refusal of the text (ProcessError's compile side) is born where it was refused
// and as said: a run it is met in passes it on as it is. The compiler's own (Error) is placed by the run that met it.
class BACKEND_API ibBackendCompileException : public ibBackendScriptException {
	friend class ibBackendException;   // ProcessError's compile side makes it placed and said
	ibBackendCompileException(const ibString& strErrorDescription) : ibBackendScriptException(strErrorDescription) {}
public:

	template <class... Args>
	[[noreturn]] static void Error(const ibString& format, const Args&... args) {
		throw ibBackendCompileException(Format(format, args...));
	}
};

// A RUN'S FAILURE — the engine refused at a line of a running module, or the script raised; placed by the frame it
// happened in.
class BACKEND_API ibBackendRuntimeException : public ibBackendScriptException {
protected:
	ibBackendRuntimeException(const ibString& strErrorDescription) : ibBackendScriptException(strErrorDescription) {}
public:

	template <class... Args>
	[[noreturn]] static void Error(const ibString& format, const Args&... args) {
		throw ibBackendRuntimeException(Format(format, args...));
	}
	template <class... Args>
	[[noreturn]] static void Error(int codeError, const Args&... args) {
		throw ibBackendRuntimeException(Format(codeError, args...));
	}
};

class BACKEND_API ibBackendInterruptException : public ibBackendException {
	ibBackendInterruptException() : ibBackendException(_("The program was stopped by the user!")) {}
public:
	static void Error();
};

// 🛑⭐⭐ A FORM WAS ASKED FOR WHERE THERE ARE NO FORMS — its own type, because it is its own KIND of
// wrong and callers need to tell it apart from everything else that can fail in the same line.
//
// USING A FORM ON THE SERVER IS NOT ALLOWED, and this exception is how that rule is enforced rather
// than worked around. A server (a background job, appserver, coderunner, a web-server worker) has
// no windows; code that reaches for one there has asked the wrong process, and softening the refusal
// to a silent null would let form-driven logic run half-done and answer DIFFERENTLY on the server
// than on the client — the failure nobody audits (Max, 2026-09-06: *"you have no right to use forms
// on the server — do not go around the rule; make a separate exception so you know the exact kind"*).
//
// ⚠ WHAT THE TYPE BUYS, AND IT IS NOT A LICENCE TO CATCH IT AT THE LEAF. A form lookup answers NULL
// for "nothing is open for this object", which is an ordinary state; folding "there are no forms in
// this process at all" into the same null makes the two indistinguishable, and then nobody can say
// WHY the form came back undefined. So the second answer is a refusal, it carries its own type, and
// it travels all the way up to whoever STARTED the code — a background job reports it in its
// `error` like any other failure, naming the line that asked. Catching it lower down is muffling:
// the run goes on doing half of what it was written to do, silently (Max, 2026-09-06: *"how will
// you understand why the form came back undefined?"* — *"you just muffled it"*).
class BACKEND_API ibBackendFormException : public ibBackendException {
	explicit ibBackendFormException(const ibString& what)
		: ibBackendException(what) {}
public:
	// The one the frameless case raises. `subject` names what was being asked for, when the caller
	// knows — "a form for 'Catalog.Goods'" — because "no forms here" is a true sentence that still
	// leaves a person hunting for which line asked.
	static void Error(const ibString& subject = ibEmptyString);
};

class BACKEND_API ibBackendAccessException : public ibBackendException {
	explicit ibBackendAccessException(const ibString& subject = ibEmptyString)
		: ibBackendException(subject.IsEmpty()
			? ibString(_("Not enough access rights for this user!"))
			: ibString::Format(_("Not enough access rights for this user: %s"), subject)) {}
public:
	// One denial, said as precisely as the caller can afford: `subject` names WHAT was refused
	// ("writing register 'Sales'") and the exception wraps it in the standard line; omitted, the
	// message reads exactly as before. During a posting run the bare form leaves the user guessing
	// which object in the chain closed the door, so gates that know pass it. The type does not
	// change, so every catch site (the web door's "forbidden" mapping included) keeps matching.
	static void Error(const ibString& subject = ibEmptyString);
};

// CODE THAT IS ONLY BEING TRIED ASKED FOR WHAT WOULD STAY when the rest is taken back (ibBackendException::IsEvalSandbox) — a letter, a
// program, a background job, a request to another system. Its own type, as the rights' is: the code is at no fault, it is the place.
class BACKEND_API ibBackendSandboxException : public ibBackendException {
	ibBackendSandboxException(const ibString& what, const ibString& advice)
		: ibBackendException(ibString::Format(
			_("%s is not done here: this code is only being tried, and it would stay when the rest is taken back"), what)
			+ (advice.IsEmpty() ? ibString() : ibT(". ") + advice)) {}
public:
	// `what` names what was asked for, `advice` - the way to have it done all the same, where there is one.
	static void Error(const ibString& what, const ibString& advice = ibEmptyString);
};

// The locks' own family (ibBackendLockException) lives in backend/lock/lockException.h, beside the lock manager.

// DB-tier exception classes (ibBackendDatabaseException +
// ibDatabaseLayerException) live in
// backend/databaseLayer/databaseLayerException.h — co-located with the
// rest of the database layer code. They derive from ibBackendException
// (declared here) but are not visible from this header. Code that
// needs to throw or specifically catch DB-tier failures includes
// `backend/databaseLayer/databaseLayerException.h`; everyone else
// catches at `ibBackendException` and is content with the message.

#pragma endregion

#endif