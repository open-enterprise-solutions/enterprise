// A CHARACTER PAST ASCII - its letter and its case as Unicode has them: ICU's simple mappings and properties, built into
// its code, no data file read. The overloads fstring.h declares beside its templates, which answer ASCII themselves and
// ask here for the rest; nothing past them includes ICU for this.

#include "core/fstring.h"

// ICU's C interface - this file and the other ICU doors of localization/ (core.vcxproj, core/CMakeLists.txt).
#include "unicode/uchar.h"   // u_isalpha, u_isupper, u_islower, u_tolower, u_toupper

bool ibIsAlpha(char32_t c) { return u_isalpha(static_cast<UChar32>(c)) != 0; }
bool ibIsUpper(char32_t c) { return u_isupper(static_cast<UChar32>(c)) != 0; }
bool ibIsLower(char32_t c) { return u_islower(static_cast<UChar32>(c)) != 0; }

char32_t ibToLower(char32_t c) { return static_cast<char32_t>(u_tolower(static_cast<UChar32>(c))); }
char32_t ibToUpper(char32_t c) { return static_cast<char32_t>(u_toupper(static_cast<UChar32>(c))); }
