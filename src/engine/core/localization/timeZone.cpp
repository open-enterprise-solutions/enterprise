#include "timeZone.h"

#include <cstdlib>   // getenv - TZ, where it names a zone
#include <map>
#include <memory>    // std::unique_ptr - a zone's rules, kept
#include <mutex>
#include <string>

// ICU's C interface - the IANA rules as ICU's data carries them, inside core.dll (core.vcxproj, core/CMakeLists.txt).
#include "unicode/ucal.h"   // a calendar on a zone: its offsets, its changes; the zone a name is, the host's zone

#include "core/core_exception.h"                 // ibCoreException - a reading the rules cannot tell
#include "core/localization/dictionary.h"   // _() - its words

namespace {

// 1970-01-01, where the rules count from, as a reading's count from the empty date.
constexpr long long kUnixEpoch = ibDateTime(1970, 1, 1).GetValue();

// The longest name a zone has is under 32; anything much longer is no zone.
constexpr std::size_t kLongestName = 64;

} // namespace

// A ZONE'S RULES: an ICU calendar on that zone, made once and kept for the process. A calendar is SET to a moment
// before it is asked, so the zone's own is never set: each thread asks a copy of its own, made the first time it asks.
struct ibTimeZone::Rules {
	icu::LocalUCalendarPointer m_calendar;
	ibString m_name;

	// This thread's calendar on the zone.
	UCalendar* Calendar() const
	{
		thread_local std::map<const Rules*, icu::LocalUCalendarPointer> t_calendars;
		icu::LocalUCalendarPointer& calendar = t_calendars[this];
		if (calendar.isNull()) {
			UErrorCode status = U_ZERO_ERROR;
			icu::LocalUCalendarPointer copy(ucal_clone(m_calendar.getAlias(), &status));
			Check(status);
			calendar = std::move(copy);
		}
		return calendar.getAlias();
	}

	// The zone's clock at a moment - the calendar set to it first.
	long long ShownAt(UCalendar* calendar, long long unixMs, UErrorCode& status) const
	{
		ucal_setMillis(calendar, static_cast<UDate>(unixMs), &status);
		return unixMs + ucal_get(calendar, UCAL_ZONE_OFFSET, &status) + ucal_get(calendar, UCAL_DST_OFFSET, &status);
	}

	long long ToLocal(long long unixMs) const
	{
		UErrorCode status = U_ZERO_ERROR;
		const long long local = ShownAt(Calendar(), unixMs, status);
		Check(status);
		return local;
	}

	long long ToUniversal(long long localMs) const
	{
		UCalendar* const calendar = Calendar();
		UErrorCode status = U_ZERO_ERROR;
		// The reading as the clock before a change shows it: a repeated hour's first showing, still summer time...
		ucal_setMillis(calendar, static_cast<UDate>(localMs), &status);
		int32_t raw = 0, dst = 0;
		ucal_getTimeZoneOffsetFromLocal(calendar, UCAL_TZ_LOCAL_FORMER, UCAL_TZ_LOCAL_FORMER, &raw, &dst, &status);
		long long instant = localMs - raw - dst;
		// …and an hour the clocks skip, read so, lands past the skip, where the clock shows another reading: the moment
		// they skip at is the change before it.
		if (ShownAt(calendar, instant, status) != localMs && U_SUCCESS(status)) {
			UDate change = 0;
			if (ucal_getTimeZoneTransitionDate(calendar, UCAL_TZ_TRANSITION_PREVIOUS_INCLUSIVE, &change, &status))
				instant = static_cast<long long>(change);
		}
		Check(status);
		return instant;
	}

	void Check(UErrorCode status) const
	{
		if (U_FAILURE(status))
			ibCoreException::Error(_("The rules of the zone %s cannot tell this reading: %s"), m_name, ibString::FromUTF8(u_errorName(status)));
	}

	// The rules of a name the database has - by any of its names: a zone renamed (Europe/Kiev, Europe/Kyiv) is one
	// zone to ICU, as Windows names some by the old name and a stock Linux knows the new. Kept for the process; null
	// for a name that is no zone. Only a name found is kept: a name is what a client says at login, and names that are
	// no zone are not to fill the process.
	static const Rules* Of(const ibString& name)
	{
		if (name.IsEmpty() || name.length() > kLongestName)
			return nullptr;
		// Torn down with the library on Windows - the other threads are gone by then, and the calendars are closed
		// before ICU's caches go (language.cpp). Elsewhere never: exit() runs a library's statics while a thread may
		// still be reading a zone.
#if defined(_MSC_VER)
		static std::mutex s_lock;
		static std::map<std::u16string, std::unique_ptr<const Rules>> s_found;
#else
		static std::mutex& s_lock = *new std::mutex();
		static auto& s_found = *new std::map<std::u16string, std::unique_ptr<const Rules>>();
#endif
		const std::u16string id(name.c_str(), name.Len());
		std::lock_guard<std::mutex> lock(s_lock);
		const auto kept = s_found.find(id);
		if (kept != s_found.end())
			return kept->second.get();

		UChar canonical[kLongestName + 1] = {};
		UBool system = false;
		UErrorCode status = U_ZERO_ERROR;
		ucal_getCanonicalTimeZoneID(id.data(), static_cast<int32_t>(id.size()), canonical, kLongestName + 1, &system, &status);
		if (U_FAILURE(status) || !system)
			return nullptr;   // a custom "GMT+03:00" is ICU's, not the database's
		icu::LocalUCalendarPointer calendar(ucal_open(id.data(), static_cast<int32_t>(id.size()), "", UCAL_GREGORIAN, &status));
		if (U_FAILURE(status))
			return nullptr;
		auto made = std::make_unique<Rules>();
		made->m_calendar = std::move(calendar);
		made->m_name = name;
		const Rules* const rules = made.get();
		s_found[id] = std::move(made);
		return rules;
	}
};

bool ibTimeZone::FromName(const ibString& name)
{
	const Rules* const rules = Rules::Of(name);
	if (rules == nullptr)
		return false;
	m_rules = rules;
	m_name = name;
	return true;
}

ibTimeZone ibTimeZone::Machine()
{
	ibTimeZone zone;
#ifndef __IBMSW__
	// TZ first when it names a zone: a name ("Europe/Kyiv", ":Europe/Kyiv") or a file under zoneinfo (its posix/ or
	// right/ copy too). A rule written out (UTC0, EET-2EEST,…) names none, and the system's zone answers.
	if (const char* const tz = std::getenv("TZ"); tz != nullptr && *tz != '\0') {
		std::string named(tz[0] == ':' ? tz + 1 : tz);
		const std::size_t under = named.find("zoneinfo/");
		if (under != std::string::npos)
			named = named.substr(under + 9);
		for (const char* copy : { "posix/", "right/" })
			if (named.rfind(copy, 0) == 0)
				named = named.substr(std::char_traits<char>::length(copy));
		if (zone.FromName(ibString::FromUTF8(named)))
			return zone;
	}
#endif
	// The system's zone, as ICU finds the host's: the system's setting on Windows, /etc/localtime elsewhere. One that
	// names no zone the rules have - a container with no /etc/localtime - is UTC.
	UChar host[kLongestName + 1] = {};
	UErrorCode status = U_ZERO_ERROR;
	const int32_t length = ucal_getHostTimeZone(host, kLongestName + 1, &status);
	if (U_SUCCESS(status) && length > 0 && length <= static_cast<int32_t>(kLongestName))
		zone.FromName(ibString(host, static_cast<size_t>(length)));
	return zone;
}

namespace {

// A reading the zone put before year 1 - or onto the empty date - is the first millisecond of year 1.
ibDateTime WithinTheCalendar(long long value)
{
	return ibDateTime(value > 0 ? value : 1);
}

} // namespace

ibDateTime ibTimeZone::ToLocal(const ibDateTime& universal) const
{
	if (universal.IsEmpty() || m_rules == nullptr)
		return universal;
	return WithinTheCalendar(m_rules->ToLocal(universal.GetValue() - kUnixEpoch) + kUnixEpoch);
}

ibDateTime ibTimeZone::ToUniversal(const ibDateTime& local) const
{
	if (local.IsEmpty() || m_rules == nullptr)
		return local;
	return WithinTheCalendar(m_rules->ToUniversal(local.GetValue() - kUnixEpoch) + kUnixEpoch);
}
