#ifndef OES_TESTS_THREAD_SPEAKS_H
#define OES_TESTS_THREAD_SPEAKS_H

// THE LANGUAGE A TEST'S THREAD SPEAKS while this stands (ibDictionary::ForThisThread), and the one its numbers take - the
// process's, with no session's over it; an empty one is the engine's own English. What was spoken before is put back.

#include "core/localization/dictionary.h"
#include "core/localization/numberSeparator.h"   // ibSetNumberSource

struct ThreadSpeaks {
	ibString m_processLanguage = ibDictionary::GetProcessLanguage();
	ibDictionary::Source m_source = ibDictionary::SetSource(nullptr);
	ibDictionary::Source m_numberSource = ibSetNumberSource(nullptr);
	explicit ThreadSpeaks(const ibString& language) { ibDictionary::SetProcessLanguage(language); }
	~ThreadSpeaks() {
		ibSetNumberSource(m_numberSource);
		ibDictionary::SetSource(m_source);
		ibDictionary::SetProcessLanguage(m_processLanguage);
	}
};

#endif
