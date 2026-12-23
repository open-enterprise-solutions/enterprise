#include "registerEnum.h"

ibValue ibTurnoverWord(const ibValue& given)
{
	if (given.IsEmpty())
		return ibValue();   // the enumeration with nothing chosen among them: it has no member to ask
	// THE MEMBER'S NUMBER: a member a script gives and an enumeration a stored setting comes back as both answer it.
	if (given.GetClassType() == g_enumTurnoverPeriodicityCLSID) {
		switch (static_cast<ibTurnoverPeriodicity>(given.GetInteger())) {
		case eTurnoverPeriod: return ibValue(ibString(ibT("Period")));
		case eTurnoverRecorder: return ibValue(ibString(ibT("Recorder")));
		case eTurnoverRecord: return ibValue(ibString(ibT("Record")));
		case eTurnoverSecond: return ibValue(ibString(ibT("Second")));
		case eTurnoverMinute: return ibValue(ibString(ibT("Minute")));
		case eTurnoverHour: return ibValue(ibString(ibT("Hour")));
		case eTurnoverDay: return ibValue(ibString(ibT("Day")));
		case eTurnoverWeek: return ibValue(ibString(ibT("Week")));
		case eTurnoverTenDays: return ibValue(ibString(ibT("TenDays")));
		case eTurnoverMonth: return ibValue(ibString(ibT("Month")));
		case eTurnoverQuarter: return ibValue(ibString(ibT("Quarter")));
		case eTurnoverHalfYear: return ibValue(ibString(ibT("HalfYear")));
		case eTurnoverYear: return ibValue(ibString(ibT("Year")));
		case eTurnoverAuto: return ibValue(ibString(ibT("Auto")));
		}
		return ibValue();
	}
	if (given.GetClassType() == g_enumTurnoverFillMethodCLSID) {
		switch (static_cast<ibTurnoverFillMethod>(given.GetInteger())) {
		case eTurnoverMovements:              return ibValue(ibString(ibT("Movements")));
		case eTurnoverMovementsAndBoundaries: return ibValue(ibString(ibT("MovementsAndBoundaries")));
		}
		return ibValue();
	}
	return given;
}

//***********************************************************************
//*                       Register in runtime                           *
//***********************************************************************

ENUM_TYPE_REGISTER(ibValueEnumTurnoverPeriodicity, "TurnoverPeriodicity", g_enumTurnoverPeriodicityCLSID);
ENUM_TYPE_REGISTER(ibValueEnumTurnoverFillMethod, "TurnoverFillMethod", g_enumTurnoverFillMethodCLSID);
