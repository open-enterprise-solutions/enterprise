#ifndef _REGISTER_ENUM_H__
#define _REGISTER_ENUM_H__

// WHAT A REGISTER'S TURNOVERS ARE ASKED BY — how finely the interval is cut, and what is reported beside the movements.
// A query's text says it as a word (`Turnovers(&From, &To, Month)`); given by a parameter it is a value of these types and
// of nothing else (Max, 2026-12-22), so a report's reader picks it from a list. A member's name IS the text's word.
// `Auto` cuts by the period fields that are read (queryLowering, ibAutoPeriods). The numbers are stored.
enum ibTurnoverPeriodicity {
	eTurnoverPeriod,      // the period asked for, whole - as nothing given
	eTurnoverRecorder,
	eTurnoverRecord,
	eTurnoverSecond,
	eTurnoverMinute,
	eTurnoverHour,
	eTurnoverDay,
	eTurnoverWeek,
	eTurnoverTenDays,
	eTurnoverMonth,
	eTurnoverQuarter,
	eTurnoverHalfYear,
	eTurnoverYear,
	eTurnoverAuto,
};

enum ibTurnoverFillMethod {
	eTurnoverMovements,
	eTurnoverMovementsAndBoundaries,
};

#pragma region enumeration
#include "backend/compiler/enumUnit.h"
class ibValueEnumTurnoverPeriodicity : public ibValueEnumeration<ibTurnoverPeriodicity> {
public:
	ibValueEnumTurnoverPeriodicity() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverPeriod, ibT("Period"), ibTRANSLATE("The whole period"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverRecorder, ibT("Recorder"), ibTRANSLATE("Recorder"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverRecord, ibT("Record"), ibTRANSLATE("Movement line"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverSecond, ibT("Second"), ibTRANSLATE("Second"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverMinute, ibT("Minute"), ibTRANSLATE("Minute"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverHour, ibT("Hour"), ibTRANSLATE("Hour"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverDay, ibT("Day"), ibTRANSLATE("Day"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverWeek, ibT("Week"), ibTRANSLATE("Week"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverTenDays, ibT("TenDays"), ibTRANSLATE("Ten days"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverMonth, ibT("Month"), ibTRANSLATE("Month"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverQuarter, ibT("Quarter"), ibTRANSLATE("Quarter"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverHalfYear, ibT("HalfYear"), ibTRANSLATE("Half year"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverYear, ibT("Year"), ibTRANSLATE("Year"));
		AddEnumeration(ibTurnoverPeriodicity::eTurnoverAuto, ibT("Auto"), ibTRANSLATE("Auto"));
	}
};
class ibValueEnumTurnoverFillMethod : public ibValueEnumeration<ibTurnoverFillMethod> {
public:
	ibValueEnumTurnoverFillMethod() : ibValueEnumeration() {}

	virtual void CreateEnumeration() {
		AddEnumeration(ibTurnoverFillMethod::eTurnoverMovements, ibT("Movements"), ibTRANSLATE("Movements"));
		AddEnumeration(ibTurnoverFillMethod::eTurnoverMovementsAndBoundaries, ibT("MovementsAndBoundaries"), ibTRANSLATE("Movements and boundaries"));
	}
};
constexpr ibClassId g_enumTurnoverPeriodicityCLSID = enum_to_clsid("EN_TPER");
constexpr ibClassId g_enumTurnoverFillMethodCLSID  = enum_to_clsid("EN_TFIL");
#pragma endregion

// WHAT `Auto` BECOMES where the period is read as it stands (`T.Period`): cut by the register's own (DecideAuto,
// queryLowering.cpp). One word with a point in it, so no text can say it, and no list offers it.
inline const ibChar* const g_autoOwnPeriod = ibT("Auto.Period");

// The word a member of either stands for; any other value as it is.
BACKEND_API ibValue ibTurnoverWord(const ibValue& given);

#endif
