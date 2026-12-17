#ifndef __IB_TRANSLATE_STATE_H__
#define __IB_TRANSLATE_STATE_H__

// Per-session state of TRANSLATION — the third of a session's slots, beside the interpreter's (ibProcUnitState)
// and the compiler's (ibCompileState): every session may speak its own language, and one server may hold bases in
// different languages. A session holds one (ibSession::GetTranslateState); a thread without a session —
// coderunner, a test — gets its own.

#include <map>

struct ibTranslateState {
	ibString m_languageCode;            // the script's override (SetLanguageCode); empty — none
	ibString m_userLanguageCode;        // the user's, set at the login (SetUserInfo)
	ibString m_defLanguageCode;         // the application's main language (SetUserLanguage, CompileRoot)

	// The application's languages: a code → the set of its Locale, for a language that names one (CompileRoot). The
	// code binds the application's texts, the Locale the platform's (Max, 2026-12-17).
	std::map<ibString, const class ibDictionary*> m_dictionaries;

	// THE ANSWER, kept ready — the hot path (ibBackendLocalization::GetUserLanguage) reads this one field: the
	// override, else the user's, else the application's. Every writer above calls Resolve.
	ibString m_resolvedLanguageCode;
	// …and the set the engine speaks it in (ibSession::GetDictionary): null — the language names no Locale.
	const class ibDictionary* m_resolvedDictionary = nullptr;

	void Resolve() {
		m_resolvedLanguageCode = !m_languageCode.IsEmpty() ? m_languageCode
			: !m_userLanguageCode.IsEmpty() ? m_userLanguageCode
			: m_defLanguageCode;
		const auto dictionary = m_dictionaries.find(m_resolvedLanguageCode);
		m_resolvedDictionary = dictionary != m_dictionaries.end() ? dictionary->second : nullptr;
	}
};

#endif
