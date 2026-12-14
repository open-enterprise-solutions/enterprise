#ifndef __VALUE_EVENT_H__
#define __VALUE_EVENT_H__

#include "backend/compiler/value.h"
#include "backend/eventDispatcher.h"   // ibValueEvent IS-A dispatcher — it dispatches by calling its named procedure

//event support — a runtime event value that is SIMULTANEOUSLY its own dispatcher (the classic old-school call).
class BACKEND_API ibValueEvent : public ibValue, public ibEventDispatcher {
	public:

	ibValueEvent();
	ibValueEvent(const ibString &eventName);

	virtual bool IsEmpty() const override { return m_eventName.IsEmpty(); }   // serves both ibValue and ibEventDispatcher

	virtual bool Init(ibValue **paParams, const long lSizeArray);
	virtual ibString GetString() const{ return m_eventName; }

	// ibEventDispatcher — run the named form procedure through the form's runtime (trailing cancel by ref).
	virtual bool Dispatch(const std::shared_ptr<ibProcUnit>& runtime, ibValue** args, long argc, ibValue& outCancel) override;

protected:
	ibString m_eventName;
};

class BACKEND_API ibValueActionEvent : public ibValueEvent {
	public:
	ibValueActionEvent();
	ibValueActionEvent(const ibString& eventName, ibActionId eventId);
private:
	// Kept from the ctor, read by nobody yet — an action event is dispatched BY NAME today
	// (ibValueEvent::m_eventName), and this id is the handle a caller would need to route one
	// without the name. Marked rather than dropped, because dropping it loses the argument too.
	[[maybe_unused]] ibActionId m_eventId;
};
#endif