#ifndef _FRMSERVER_EXCEPTION_H__
#define _FRMSERVER_EXCEPTION_H__

#include "frmserver/frmserver.h"
#include "backend/backend_exception.h"   // ibBackendException — the engine's family this one stands beside

// ⭐ THE FORM SERVER'S REFUSAL — a form, its element or attribute, the client host refused what was asked of it. A
// family of its own, as the core's and the engine's are: not a failure of a module's code, so it is said as it was, a
// message with no line to go to, and a script's Try takes it like any other.
class FRMSERVER_API ibFrmServerException : public ibBackendException {
protected:
	ibFrmServerException(const ibString& strErrorDescription) : ibBackendException(strErrorDescription) {}
public:

	template <class... Args>
	[[noreturn]] static void Error(const ibString& format, const Args&... args) {
		throw ibFrmServerException(Format(format, args...));
	}
};

#endif
