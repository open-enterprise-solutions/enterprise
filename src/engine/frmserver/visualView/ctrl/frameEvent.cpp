////////////////////////////////////////////////////////////////////////////
//	Author		: Maxim Kornienko
//	Description : base - events 
////////////////////////////////////////////////////////////////////////////

#include "control.h"

//////////////////////////////////////////////////////////////////////



//////////////////////////////////////////////////////////////////////

ibValueFrame::ibValueEventContainer::ibValueEventContainer() : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true),
m_controlEvent(nullptr)
{
}

ibValueFrame::ibValueEventContainer::ibValueEventContainer(ibValueFrame* controlEvent) : ibValueDynamicMembers(ibValueTypes::TYPE_VALUE, true),
m_controlEvent(controlEvent)
{
	m_members.Bind(this, &ibValueEventContainer::FillMembers);
}

#include "backend/system/value/valueMap.h"
//#include "backend/system/value/valueEvent.h"

ibValueFrame::ibValueEventContainer::~ibValueEventContainer()
{
}

std::shared_ptr<ibValueIteratorState> ibValueFrame::ibValueEventContainer::CreateIterator()
{
	class State : public ibValueIteratorState {
	public:
		explicit State(ibValueFrame* host) : m_host(host) {}
		bool MoveNext(ibValue& current) override {
			if (m_started) ++m_pos; else m_started = true;
			if (m_pos >= m_host->GetEventCount()) return false;
			ibEvent* ev = m_host->GetEvent(m_pos);
			if (ev == nullptr) {
				current = ibValue();
				return true;
			}
			ibValue retEvent;
			ev->GetDataValue(retEvent);
			current = retEvent;
			return true;
		}
		void Reset() override { m_pos = 0; m_started = false; }
	private:
		ibValueFrame* m_host;
		unsigned int m_pos = 0;
		bool m_started = false;
	};
	return std::make_shared<State>(m_controlEvent);
}

#include "backend/appData.h"

bool ibValueFrame::ibValueEventContainer::SetAt(const ibValue& varKeyValue, const ibValue& varValue)
{
	const ibNumber number = varKeyValue.GetNumber();
	if (m_controlEvent->GetEventCount() < number.ToUInt())
		return false;
	ibEvent* event = m_controlEvent->GetEvent(number.ToUInt());
	if (event == nullptr) return false;
	//ibValueEvent* eventValue = nullptr;
	//if (varValue.ConvertToValue(eventValue)) {
	//	event->SetValue(eventValue->GetString());
	//}
	//else {
	//	event->SetValue(wxEmptyString);
	//}
	//return true;
	return event->SetDataValue(varValue);
}

bool ibValueFrame::ibValueEventContainer::GetAt(const ibValue& varKeyValue, ibValue& pvarValue)
{
	if (varKeyValue.GetType() == ibValueTypes::TYPE_STRING)   // by its name, as the form's controls are
		return Property(varKeyValue, pvarValue);
	ibNumber number = varKeyValue.GetNumber();
	if (m_controlEvent->GetEventCount() < number.ToUInt())
		return false;
	ibEvent* event = m_controlEvent->GetEvent(number.ToUInt());
	if (event == nullptr) return false;
	//wxString eventValue = event->GetValue();
	//if (eventValue.IsEmpty())
	//	return false;
	//pvarValue = new ibValueEvent(eventValue);
	//return true;
	return event->GetDataValue(pvarValue);
}

bool ibValueFrame::ibValueEventContainer::Property(const ibValue& varKeyValue, ibValue& cValueFound)
{
	const ibString& key = varKeyValue.GetString();
	for (unsigned int idx = 0; idx < m_controlEvent->GetEventCount(); idx++) {
		ibEvent* event = m_controlEvent->GetEvent(idx);
		if (event == nullptr) continue;
		if (stringUtils::IsSameAs(key, event->GetName())) {
			//cValueFound = new ibValueEvent(event->GetName());
			//return true;
			return event->GetDataValue(cValueFound);
		}
	}
	return false;
}

enum
{
	enControlProperty,
	enControlCount
};

void ibValueFrame::ibValueEventContainer::FillMembers(ibMemberTable& helper) const
{
	helper.AppendFunc(ibT("Property"), 2, ibT("Property(key : string, valueFound : event)"));
	helper.AppendFunc(ibT("Count"), ibT("Count()"));

	for (unsigned int idx = 0; idx < m_controlEvent->GetEventCount(); idx++) {
		ibEvent* event = m_controlEvent->GetEvent(idx);
		if (event == nullptr)
			continue;
		helper.AppendProp(event->GetName());
	}
}

bool ibValueFrame::ibValueEventContainer::SetPropVal(const long lPropNum, const ibValue& varPropVal)
{
	//ibValueEvent* eventValue = nullptr;
	if (m_controlEvent->GetEventCount() < (unsigned int)lPropNum)
		return false;
	ibEvent* event = m_controlEvent->GetEvent(lPropNum);
	if (event == nullptr) return false;
	//if (varPropVal.ConvertToValue(eventValue)) {
	//	event->SetValue(eventValue->GetString());
	//}
	//else {
	//	event->SetValue(wxEmptyString);
	//}
	//return true;
	return event->SetDataValue(varPropVal);
}

bool ibValueFrame::ibValueEventContainer::GetPropVal(const long lPropNum, ibValue& pvarPropVal)
{
	if (m_controlEvent->GetEventCount() < (unsigned int)lPropNum)
		return false;

	ibEvent* event = m_controlEvent->GetEvent(lPropNum);
	if (event == nullptr) return false;

	// Undefined while nothing is set — asked of what the event fires through, a name or a function written in place.
	if (event->GetDispatcher() == nullptr) return true;
	return event->GetDataValue(pvarPropVal);
}

#include "backend/system/value/valueType.h"

bool ibValueFrame::ibValueEventContainer::CallAsFunc(const long lMethodNum, ibValue& pvarRetValue, ibValue** paParams, const long lSizeArray)
{
	switch (lMethodNum)
	{
	case enControlProperty:
	{	ibValue defaultVal;
		pvarRetValue = Property(*paParams[0], lSizeArray > 1 ? *paParams[1] : defaultVal); }
		return true;
	case enControlCount:
		pvarRetValue = Count();
		return true;
	}

	return false;
}

//**********************************************************************
//*                       Runtime register                             *
//**********************************************************************

SYSTEM_TYPE_REGISTER(ibValueFrame::ibValueEventContainer, "EventContainer", system_to_clsid("VL_EVCT"));
