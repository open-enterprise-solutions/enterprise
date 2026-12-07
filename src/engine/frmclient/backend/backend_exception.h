#ifndef _FRMCLIENT_BACKEND_EXCEPTION_H__
#define _FRMCLIENT_BACKEND_EXCEPTION_H__

#include "core/core_exception.h"

// A REFUSAL — the engine's ibBackendException is a core one (core/core_exception.h) carrying the rest of what the engine
// knows; the client's is the core's: thrown with what was wrong, and caught where a person is told (a settings window
// that stays open on the offending setting). A file base's engine in this process raises its own, which is one too.
using ibBackendException = ibCoreException;

// A READ THAT CANNOT GO ON — the engine's ibBackendRuntimeException, as the client's copies of the engine raise it (a
// setting's own checks).
class ibBackendRuntimeException : public ibCoreException {
public:

	template <typename... Args>
	static void Error(const ibString& format, Args... args) {
		throw ibBackendRuntimeException(ibString::Format(format, args...));
	}

private:

	explicit ibBackendRuntimeException(const ibString& description) : ibCoreException(description) {}
};

#endif
