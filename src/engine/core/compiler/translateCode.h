#ifndef __TRANSLATE_CODE_H__
#define __TRANSLATE_CODE_H__

#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#include <execution>
#include <map>
#include <vector>
#include <wctype.h>

#include "core/compiler/codeDef.h"
#include "core/variant.h"   // a constant as the text writes it — a lexer reads values, never references
// The lexer's name tables — keywords and #Define alike — are matched case-insensitively and consulted for
// EVERY identifier the lexer meets, so the folding belongs in their comparator (ibCaseFoldLess): the
// alternative is upper-casing the query into a throw-away wxString once per token, per table.
#include "core/stringUtils.h"

//List of keywords
struct ibKeyWords {
	ibString m_strKeyWord;
	ibString m_strShortDescription;
};

extern CORE_API struct ibKeyWords s_listKeyWord[];

enum {
	LEXEM_ADD = 0,
	LEXEM_ADDDEF,
	LEXEM_IGNORE,
};

// ⭐⭐ WHAT THIS PASS OVER THE TEXT IS FOR. The jobs differ as JOBS, not as a switch per behaviour:
// a text about to become bytecode wants the language entire, a text somebody is typing into wants
// the parts that are stable under a half-written line. Naming the job is what lets the next one —
// a pass that only needs block structure, say — arrive as a mode rather than as another flag.
//
// `Editing` differs from `Compile` in exactly one thing today, and it is the whole reason the editor
// used to carry a tokeniser of its own: the preprocessor does not run. Compiling, `#define`
// registers a name, `#ifdef` HIDES the code it excludes and a malformed `#region` is an error —
// while somebody is typing, they are LOOKING at the code `#ifdef` would hide, and the directive
// under the caret is half-written by definition. So a directive line is read past as what it then
// is: a line that is not code.
enum class ibLexemMode {
	Compile = 0,   // everything the language says, the preprocessor included
	Editing,       // a text being written: a directive's line is not code
};

//definitions
#define UTF8_LEXEM_TRANSLATE 

class CORE_API ibTranslateCode;

// What a compile is given to read: its names, its text and its kind.
class CORE_API ibCompilableSourceCode {
public:
	virtual ~ibCompilableSourceCode() = default;

	virtual ibString GetFullName() const = 0;
	virtual ibString GetDocPath() const = 0;
	virtual ibString GetFileName() const = 0;
	virtual ibString GetModuleText() const = 0;

	// Only functions: its text holds no statements of its own.
	virtual bool IsSharedModule() const = 0;
	// It has no compile of its own: its lexems are read in front of the text of whoever binds it.
	virtual bool IsGlobalModule() const = 0;
};

//storing one primitive from the source code
struct CORE_API ibLexem {

	//lexem type:
	short m_lexType;

	//lexem content:
	short m_numData;			// keyword number (KEYWORD) or delimiter symbol (DELIMITER)
	ibString m_strData;			// or identifier name (variable, function, etc.)
	ibVariant m_valData;		// value, if it is a constant or real identifier name

	// Per-lexem source attribution lives on the owning ibTranslateCode —
	// every lexem of one module shares the same module name / doc-path /
	// file name. Storing them per-lexem (as 3 wxStrings) was a measurable
	// hit during retokenization: 4 wxString members × N lexems per
	// reserve/_Reallocate amplified the modify-event handler cost.
	// m_translateCode must outlive the lexem; for #define lexems stored
	// in ibDefineCollection it is reset to nullptr (string accessors
	// return empty) and rebound by the consumer at expansion time.
	const ibTranslateCode* m_translateCode = nullptr;

	unsigned int m_numLine;		//source line number (for breakpoints)
	unsigned int m_numString;	//source text number (for error output)

#ifdef UTF8_LEXEM_TRANSLATE
	unsigned int m_numUtf8String; //source text number
#endif

public:

	const ibString& GetModuleName() const;
	const ibString& GetDocPath()    const;
	const ibString& GetFileName()   const;

	unsigned int GetLine() const { return m_numLine + 1; }
	unsigned int GetLength() const {
		if (m_lexType == DELIMITER)
			return 1;
		else if (m_lexType == IDENTIFIER)
			return m_strData.length();
		else if (m_lexType == CONSTANT && m_valData.GetType() == ibValueTypes::TYPE_DATE)
			return m_strData.length() + 2;
		else if (m_lexType == CONSTANT && m_valData.GetType() == ibValueTypes::TYPE_STRING)
			return m_strData.length() + 2;
		else if (m_lexType == CONSTANT)
			return m_strData.length();
		else if (m_lexType == KEYWORD)
			return m_strData.length();
		return 0;
	}

	unsigned int StartPos() const { return m_numString; }
	unsigned int EndPos() const { return m_numString + GetLength(); }

	//Constructor:
	ibLexem() :
		m_lexType(0),
		m_numData(0),
		m_numLine(0),
#ifdef UTF8_LEXEM_TRANSLATE
		m_numString(0),
		m_numUtf8String(0)
#else
		m_numString(0)
#endif
	{
	}

	// Bind to owning translate up front — used by ibTranslateCode ctors
	// for the recycled m_current_lex member so the back-pointer is set
	// in the mem-init list, no post-ctor assignment.
	explicit ibLexem(const ibTranslateCode* tc) :
		m_lexType(0),
		m_numData(0),
		m_translateCode(tc),
		m_numLine(0),
#ifdef UTF8_LEXEM_TRANSLATE
		m_numString(0),
		m_numUtf8String(0)
#else
		m_numString(0)
#endif
	{
	}

	ibLexem(const ibLexem& src) :
		m_lexType(src.m_lexType),
		m_numData(src.m_numData),
		m_strData(src.m_strData),
		m_valData(src.m_valData),
		m_translateCode(src.m_translateCode),
		m_numLine(src.m_numLine),
#ifdef UTF8_LEXEM_TRANSLATE
		m_numString(src.m_numString),
		m_numUtf8String(src.m_numUtf8String)
#else
		m_numString(src.m_numString)
#endif // UTF8_LEXEM_TRANSLATE
	{
	}

	// noexcept move so vector<ibLexem>::reserve / emplace_back use moves
	// (pointer-swap of wxString internals, the constant's move) on
	// realloc instead of falling back to copy for strong-exception
	// guarantee.
	ibLexem(ibLexem&& src) noexcept :
		m_lexType(src.m_lexType),
		m_numData(src.m_numData),
		m_strData(std::move(src.m_strData)),
		m_valData(std::move(src.m_valData)),
		m_translateCode(src.m_translateCode),
		m_numLine(src.m_numLine),
#ifdef UTF8_LEXEM_TRANSLATE
		m_numString(src.m_numString),
		m_numUtf8String(src.m_numUtf8String)
#else
		m_numString(src.m_numString)
#endif // UTF8_LEXEM_TRANSLATE
	{
		src.m_lexType = 0;
		src.m_numData = 0;
		// m_translateCode intentionally not nulled — recycled m_current_lex
		// keeps its back-pointer across emplace_back(std::move(...)), so
		// the ibTranslateCode ctor's one-time bind is enough.
		src.m_numLine = 0;
		src.m_numString = 0;
#ifdef UTF8_LEXEM_TRANSLATE
		src.m_numUtf8String = 0;
#endif
	}

	ibLexem& operator =(const ibLexem& src)
	{
		m_lexType = src.m_lexType;
		m_numData = src.m_numData;
		m_numLine = src.m_numLine;
		m_numString = src.m_numString;
#ifdef UTF8_LEXEM_TRANSLATE
		m_numUtf8String = src.m_numUtf8String;
#endif

		m_valData = src.m_valData;
		m_strData = src.m_strData;
		m_translateCode = src.m_translateCode;

		return *this;
	}

	ibLexem& operator =(ibLexem&& src) noexcept
	{
		m_lexType = src.m_lexType;
		m_numData = src.m_numData;
		m_numString = src.m_numString;
		m_numLine = src.m_numLine;

		m_valData = std::move(src.m_valData);
		m_strData = std::move(src.m_strData);
		m_translateCode = src.m_translateCode;

		src.m_lexType = 0;
		src.m_numData = 0;
		// m_translateCode kept on src — see move-ctor comment.
		src.m_numLine = 0;
		src.m_numString = 0;
#ifdef UTF8_LEXEM_TRANSLATE
		src.m_numUtf8String = 0;
#endif
		return *this;
	}
};

typedef std::vector<ibLexem> ibLexemList;

// ONE THING THE TEXT COULD NOT BE READ AS — a malformed number, date or string, a directive out of
// place. The translator does not stop on it and does not decide what it means: it notes it and reads
// on, so the stream is whole however broken the text, and its owner says what a refusal is to it —
// a compile raises, an editor colours what it has, an outside client shows a diagnostic.
struct ibTranslateRefusal {

	ibTranslateRefusal(int codeError, unsigned int currPos, unsigned int currLine,
		const ibString& errorDesc, const ibTranslateCode* translateCode) :
		m_codeError(codeError), m_currPos(currPos), m_currLine(currLine),
		m_errorDesc(errorDesc), m_translateCode(translateCode)
	{
	}

	int          m_codeError;            // ibScriptError (codeDef.h)
	unsigned int m_currPos;              // in the text of the translator that raised it
	unsigned int m_currLine;             // 1-based
	ibString     m_errorDesc;

	// Who raised it — the attribution and the text it points into, as on ibLexem. A module read as a
	// part of another (AppendModule) raises in its own text.
	const ibTranslateCode* m_translateCode;
};

/***************************************************
ibTranslateCode — the stage that reads a source text into lexems.
Load() takes the text, Translate() reads it into m_listLexem.
****************************************************/

class CORE_API ibTranslateCode {
	// ibLexem reads m_strModuleName / m_strDocPath / m_strFileName via
	// its back-pointer accessors (GetModuleName / GetDocPath / GetFileName)
	// — those fields are protected, so grant friendship.
	friend struct ibLexem;

	// A module's #Define table, and one link of the scope chain: module ->
	// parent module -> ... -> the process-wide root (ms_listDefine).
	//
	// READS walk the chain; WRITES never leave the local map. Defining a name an
	// ancestor already holds SHADOWS it here rather than overwriting the ancestor's
	// entry — the parent link is a `const` pointer, so that is enforced by the type
	// and not by discipline. That is what makes the static root safe to share across
	// sessions compiling concurrently: nothing reachable from a compile path can
	// write above itself, so the shared state is immutable and needs no lock. If the
	// platform (or a plugin) ever needs to seed defines into the root, it has to
	// un-const it deliberately — which is the moment to answer "seeded when, by whom,
	// before which session" rather than to discover the answer under load.
	class ibDefineCollection {
	public:
		ibDefineCollection() : m_parentDefine(nullptr) {};

		void Clear() { m_defineList.clear(); }
		void SetParent(const ibDefineCollection* parent) { m_parentDefine = parent; }

		// #Undef — local only, symmetric with SetDefine: an ancestor's define
		// is not ours to remove.
		void RemoveDef(const ibString& strName);
		bool HasDefine(const ibString& strName) const { return FindDefine(strName) != nullptr; }
		// The lookup, chain-walking and read-only: nullptr when nobody defines the
		// name. Callers expand from the returned list by COPY — it is a dictionary
		// entry shared with every other expansion site, not scratch space.
		const ibLexemList* FindDefine(const ibString& strName) const;
		void SetDefine(const ibString& strName, const ibLexemList* src);
		void SetDefine(const ibString& strName, const ibString& strValue);

	private:

		std::map<ibString, ibLexemList, ibCaseFoldLess> m_defineList;//name -> its lexemes, owned by value
		const ibDefineCollection* m_parentDefine;
	};

	// The root every module chain ends at. Empty for the whole process lifetime
	// today; const so it stays that way by construction — see ibDefineCollection.
	static const ibDefineCollection ms_listDefine;

public:

	// The syntax comes first and has no default: no owner reads a text without saying how it is spelled.
	explicit ibTranslateCode(short codeStyle);
	ibTranslateCode(short codeStyle, const ibString& strModuleName, const ibString& strDocPath);
	ibTranslateCode(short codeStyle, const ibString& strFileName);

	virtual ~ibTranslateCode();

	bool HasDefine(const ibString& strName) const {
		if (m_defineList != nullptr)
			return m_defineList->HasDefine(strName);
		return false;
	};

	//methods:
	void Load(const ibString& strCode);
	void Load(const ibCompilableSourceCode& sourceCode); // its names and its text

	void AppendModule(ibTranslateCode* module);
	void RemoveModule(ibTranslateCode* module);

	virtual void OnSetParent(ibTranslateCode* setParent);

	virtual void Clear();
	void ClearLexem() { m_listLexem.resize(0); } // resetting and free data to reuse an object
	size_t GetLexCount() const { return m_listLexem.size(); } // token count after Translate
	const ibLexem& GetLexAt(size_t index) const { return m_listLexem.at(index); } // out of range throws
	// ...and whether this sign stands there; past the end none does
	bool IsDelimiter(size_t index, const ibChar& c) const {
		return index < m_listLexem.size() && m_listLexem[index].m_lexType == DELIMITER && c == m_listLexem[index].m_numData;
	}

	// HAS IT BEEN LEXED. The question a caller actually asks — the editor asks it before patching,
	// because a patch has no baseline without a full pass first. Comparing GetLexCount() with
	// zero says HOW the answer is stored; this says what is being asked.
	bool HasLexem() const { return !m_listLexem.empty(); }

	// What this pass is for — see ibLexemMode. Set before lexing; a compile never touches it.
	void SetLexemMode(ibLexemMode mode) { m_lexemMode = mode; }

	// THE SYNTAX THE TEXT IS WRITTEN IN — the owner's to say: the session's compile state holds it
	// (ibCompileState), and whoever reads a text of that session gives it to the constructor. An owner that
	// lives across texts (the compiler, the editor) says it again here before lexing — the studio may
	// have switched it since. It decides which words are keywords (IsAllowedKey).
	void SetCodeStyle(short codeStyle) { m_codeStyle = codeStyle; }
	short GetCodeStyle() const { return m_codeStyle; }

	bool Translate();

	// WHAT AN EDIT DID TO THE TEXT, in the terms the stream is stored in. One argument rather than
	// three-or-four, and the `#ifdef` stops travelling to every call site: whether coordinates are
	// counted in UTF-8 as well is the STREAM's business, so it is settled here once.
	struct ibTextEdit {
		unsigned int m_line = 0;     // line the edit landed on
		int m_lineOffset = 0;        // lines added (> 0) or removed (< 0)
		int m_posOffset = 0;         // characters added (> 0) or removed (< 0)
#ifdef UTF8_LEXEM_TRANSLATE
		int m_posOffsetUtf8 = 0;
#endif
	};

	// ⭐ THE PATCH — re-lex what the edit touched and SHIFT the rest, instead of re-reading the
	// module. It lives here because m_listLexem lives here: the editor owned this walk while the
	// data every line of it rewrites belonged to the translator.
	//
	// Everything from the edit onwards is re-tokenised to the end of the affected line; everything
	// after it keeps its lexems and has its coordinates moved.
	//
	// Why it exists at all: a full pass over a large module is fractions of a second, which per
	// KEYSTROKE is not slow — it is unusable.
	void Translate(const ibTextEdit& edit);

	// ⭐⭐ WHAT THE CARET IS STANDING IN — the question that decides WHICH answer a completion
	// wants, and the only one that has to be asked of the TOKENS rather than of a value.
	//
	// THREE PLACES, AND A BOOL CANNOT CARRY THREE. This was a bool return (`hasKeyword`) beside a
	// bool out-parameter (`hasPoint`) — four combinations standing for three states, with the
	// precedence between them written out again at each of the two call sites. Naming the places
	// puts that precedence in one place and lets a reader see the whole answer at once.
	enum class ibCaretPlace {
		OpenCode,    // anything in scope may be written here
		AfterDot,    // a member access — offer what the expression to the left holds
		InKeyword,   // completing a keyword's own domain: `New` / `Type` want type names
	};

	// The answer, whole. `m_expression` is the dotted expression to the left of the caret, `m_keyword`
	// the keyword being completed or the call being written into, `m_word` the identifier under the
	// caret — which is what a list filters by, not part of the question.
	struct ibCaretText {
		ibCaretPlace m_place = ibCaretPlace::OpenCode;
		ibString     m_expression;
		ibString     m_keyword;
		ibString     m_word;
	};

	// It walks this object's lexem stream and nothing else, which is why it belongs to the stream's
	// owner: it sat on the editor because that is where it was written, and the second reader
	// (script_complete) had to include an editor header to reach it.
	ibCaretText CaretAt(unsigned int caret) const;

	// Was the token just emitted a `.`? Asked while classifying the NEXT word:
	// in a property position (`sel.Where`, `q.Select`) a contextual keyword is a
	// member NAME, and stamping it KEYWORD there breaks the parse and the
	// editor's completion after the dot. The lexer already holds what it emitted;
	// asking costs nothing and is decided at the one place that classifies.
	bool PreviousLexemIsDot() const {
		return !m_listLexem.empty()
			&& m_listLexem.back().m_lexType == DELIMITER
			&& m_listLexem.back().m_numData == (short)'.';
	}

protected:
	// Notes a refusal at `currPos` and returns — the read goes on (see ibTranslateRefusal).
	void Refuse(int codeError, unsigned int currPos, const ibString& errorDesc = ibEmptyString) const;
public:

	inline void SkipSpaces() const;

	// THE REST OF THIS LINE IS NOT CODE — read past it. A preprocessor directive's effect IS its
	// line, so while editing (ibLexemMode) the line goes as one thing rather than token by token;
	// its argument word would otherwise arrive as a stray identifier. Same bookkeeping as the
	// comment skip inside SkipSpaces, which is the other thing that is not code.
	void SkipLine() const;

	// The dotted expression ending at the `.` at `dotAt` — see the definition.
	ibString ExpressionEndingAt(size_t dotAt) const;

	bool IsByte(const ibChar& c) const;
#pragma region get_byte
	bool GetByte() const { return GetByte(nullptr); }
	bool GetByte(ibChar& c) const { return GetByte(&c); }
	bool GetByte(ibChar* c) const;
#pragma endregion  

	bool IsWord() const;
#pragma region get_word
	bool GetWord(bool realName = false, bool get_point = false) const { return GetWord(nullptr, nullptr, realName, get_point); }
	bool GetWord(ibString& strWord, bool realName = false, bool get_point = false) const { return GetWord(&strWord, nullptr, realName, get_point); }
	bool GetWord(ibString& strWord, ibString& strRealName, bool realName = false, bool get_point = false) const { return GetWord(&strWord, &strRealName, realName, get_point); }
	bool GetWord(ibString* strWord, ibString* strRealName, bool realName, bool get_point) const;
#pragma endregion  

	bool IsNumber() const;
#pragma region get_number
	bool GetNumber() const { return GetNumber(nullptr); }
	bool GetNumber(ibString& strNumber) const { return GetNumber(&strNumber); }
	bool GetNumber(ibString* strNumber) const;
#pragma endregion  

	bool IsString() const;
#pragma region get_string
	bool GetString() const { return GetString(nullptr); }
	bool GetString(ibString& strString) const { return GetString(&strString); }
	bool GetString(ibString* strString) const;
#pragma endregion  

	bool IsDate() const;
#pragma region get_date
	bool GetDate() const { return GetDate(nullptr); }
	bool GetDate(ibString& strDate) const { return GetDate(&strDate); }
	bool GetDate(ibString* strDate) const;
#pragma endregion 

	bool IsEnd() const;

	int IsKeyWord(const ibString& sKeyWord) const;

	// The words the preprocessor owns. Asked from the full pass and from the patch, written out
	// once — a ninth directive must not be able to reach only one of them.
	static bool IsDirective(short keyword) {
		return keyword == KEY_DEFINE || keyword == KEY_UNDEF
			|| keyword == KEY_IFDEF || keyword == KEY_IFNDEF
			|| keyword == KEY_ELSEDEF || keyword == KEY_ENDIFDEF
			|| keyword == KEY_REGION || keyword == KEY_ENDREGION;
	}
	static ibString GetKeyWord(int keyword);

	ibString GetStrToEndLine() const;
	void PrepareFromCurrent(int nMode, const ibString& strName = ibEmptyString);

	// WHOSE TEXT THIS IS — what every lexem and every refusal is attributed to. The owner says it
	// before the text is read; a module says it again whenever it is compiled from its metaobject.
	void SetModuleName(const ibString& strModuleName) { m_strModuleName = strModuleName; }
	const ibString& GetModuleName() const { return m_strModuleName; }
	void SetDocPath(const ibString& strDocPath) { m_strDocPath = strDocPath; }
	const ibString& GetDocPath() const { return m_strDocPath; }
	void SetFileName(const ibString& strFileName) { m_strFileName = strFileName; }
	const ibString& GetFileName() const { return m_strFileName; }

	// What the last full Translate could not read, in the order met — see ibTranslateRefusal. A module
	// read as a part of this one (AppendModule) adds its own.
	size_t GetRefusalCount() const { return m_listRefusal.size(); }
	const ibTranslateRefusal& GetRefusalAt(size_t index) const { return m_listRefusal.at(index); } // out of range throws

	const ibString& GetBuffer() const { return m_strBuffer; }
	unsigned int GetBufferSize() const { return m_strBuffer.size(); }

	unsigned int GetCurrentLine() const { return m_currentLine; }
	unsigned int GetCurrentPos() const { return m_currentPos; }

#ifdef UTF8_LEXEM_TRANSLATE
	unsigned int GetCurrentUtf8Pos() const { return m_currentUtf8Pos; }
#endif

public:

	// The keyword index used to live here as a public static map, filled by a
	// public LoadKeyWords() that every ctor called behind an `if (empty())` check.
	// It is derived from s_listKeyWord and nothing else, and has exactly one reader,
	// so it is now a build-once immutable table living inside IsKeyWord itself.

	// Per-keyword availability gate. Reads this translator's code style and
	// hides VES-only block-fence keywords (Then / Do / EndIf / EndDo /
	// EndFunction / EndProcedure / EndTry) when CES is active — brace-
	// style sources have no place for them. `IsKeyWord` consults this
	// itself, so lexer / highlighter / autocomplete / parser inherit
	// the filter without per-callsite plumbing.
	bool IsAllowedKey(int keywordId) const;

protected:

#ifdef UTF8_LEXEM_TRANSLATE

	inline unsigned int GetUtf8CharOffset(const ibChar& c) const {

		unsigned int code = static_cast<unsigned int>(c);

		//    Char. number range   |        UTF-8 octet sequence
		//       (hexadecimal)     |              (binary)
		//   ----------------------+---------------------------------------------
		//   0000 0000 - 0000 007F | 0xxxxxxx
		//   0000 0080 - 0000 07FF | 110xxxxx 10xxxxxx
		//   0000 0800 - 0000 FFFF | 1110xxxx 10xxxxxx 10xxxxxx
		//   0001 0000 - 0010 FFFF | 11110xxx 10xxxxxx 10xxxxxx 10xxxxxx
		//
		//   Code point value is stored in bits marked with 'x', lowest-order bit
		//   of the value on the right side in the diagram above.
		//                                                        (from RFC 3629)

		if (code <= 0x7F)
			return 1;
		else if (code <= 0x07FF)
			return 2;
		else if (code < 0xFFFF)
			return 3;
		else if (code <= 0x10FFFF)
			return 4;

		ibFAIL_MSG(ibT("trying to encode undefined Unicode character"));
		return 0;
	}

	inline void SetUtf8CharOffset(const ibChar& c, unsigned int& raw_pos) const {
		raw_pos += GetUtf8CharOffset(c);
	}

#endif // UTF8_LEXEM_TRANSLATE

	size_t CalcAllocSize() const;

	//current lexem
	ibLexem m_current_lex;

	//methods and variables for text parsing
	std::vector<ibTranslateCode*> m_listTranslateCode;

	//Support for "defines":
	ibDefineCollection* m_defineList;

	bool m_bAutoDeleteDefList;
	int m_nModePreparing;

	// See ibLexemMode. Compile by default: everything that becomes bytecode wants the whole language.
	ibLexemMode m_lexemMode = ibLexemMode::Compile;

	// See SetCodeStyle. Given by the owner at construction, refreshed by one that lives across texts.
	short m_codeStyle;

	//attributes:
	ibString m_strModuleName;//name of the compiled module (to display information in case of errors)
	ibString m_strDocPath; // unique path to the document
	ibString m_strFileName; // path to the file (an external data tool's or report's)

	// Reading position over m_strBuffer. Clear() — reached through Load() — resets
	// all four, so every path that loads text before parsing it is covered; the
	// INITIALISERS are what covers a reader that runs before any text arrives.
	// Left uninitialised, the same shape on ibCompileCode's lexem cursor made the
	// whole eval / watch path answer "Module code expected".
	unsigned int m_bufferSize = 0;//size of the original text

	//original and upper text :
	ibString m_strBuffer, m_strBUFFER;

	mutable unsigned int m_currentPos = 0; //current position of the processed text
	mutable unsigned int m_currentLine = 0; //current line of the processed text
#ifdef UTF8_LEXEM_TRANSLATE
	mutable unsigned int m_currentUtf8Pos = 0; //current raw position of the processed text
#endif // UTF8_LEXEM_TRANSLATE

	//intermediate array with lexemes:
	std::vector<ibLexem> m_listLexem;

	// See GetRefusalCount. Mutable because Refuse is const — the scanners that raise are const
	// over the text, and noting what they could not read does not change it.
	mutable std::vector<ibTranslateRefusal> m_listRefusal;
};

//empty lexem  
extern CORE_API const ibLexem gs_nullLexem;

#endif