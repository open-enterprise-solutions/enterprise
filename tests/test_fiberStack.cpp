// A server session runs on a fiber. The recursion guard has to be the thing
// that stops a script, an expression and a JSON value — a guard page must
// not be. These run on a fiber and require the refusal, not a dead process.

#include <gtest/gtest.h>
#include <wx/string.h>   // wxT, wxString - the engine's headers include no wx

#include "backend/backend_exception.h"
#include "backend/compiler/compileCode.h"
#include "backend/compiler/procUnit.h"
#include "core/query/queryParser.h"
#include "backend/session/session.h"
#include "core/core_exception.h"
#include "core/fiber/fiber.h"
#include "core/memory/memoryStream.h"
#include "core/serialize/dataBuilder.h"
#include "core/serialize/provider/jsonProvider.h"

#include <functional>
#include <string>
#include <vector>

namespace {

struct ibFiberRun {
	std::function<void()> fn;
};

void FiberEntry(void* arg)
{
	static_cast<ibFiberRun*>(arg)->fn();
}

// Runs `fn` on a fresh fiber and rethrows whatever escaped it. The fiber's
// own entry stores that exception; it does not cross the switch.
void RunOnFiber(const std::function<void()>& fn, std::size_t reserve = ibFiber::kStackReserve)
{
	ibFiber::ConvertThread();
	struct Release {
		~Release() { ibFiber::ReleaseThread(); }
	} release;

	ibFiberRun call;
	call.fn = fn;
	ibFiber* fiber = ibFiber::Create(&FiberEntry, &call, reserve);
	ibFiber::Scheduler()->SwitchTo(fiber);
	const std::exception_ptr escaped = fiber->TakeException();
	const bool finished = fiber->Finished();
	ibFiber::Destroy(fiber);
	if (!finished)
		throw std::runtime_error("fiber returned without finishing");
	if (escaped)
		std::rethrow_exception(escaped);
}

ibString Refusal(const std::function<void()>& fn, std::size_t reserve = ibFiber::kStackReserve)
{
	try {
		RunOnFiber(fn, reserve);
	}
	catch (const ibBackendException& err) {
		return err.GetErrorDescription();
	}
	catch (const ibCoreException& err) {
		return err.GetErrorDescription();
	}
	return ibString();
}

// THE CODE THESE TESTS WRITE IS VES (If…Then…EndIf). The style is the current session's, and it is shared: a fixture
// that runs an application sets it to the application's, and a suite that ran before this one could leave it so.
// So each compile here pins the style for itself and puts back what it found — the order the suites run in decides
// nothing.
class ibVesCodeStyle {
public:
	ibVesCodeStyle() { ibCompileCode::SetCodeStyle(CODE_VES); }
	~ibVesCodeStyle() { ibCompileCode::SetCodeStyle(m_saved); }
	ibVesCodeStyle(const ibVesCodeStyle&) = delete;
	ibVesCodeStyle& operator=(const ibVesCodeStyle&) = delete;
private:
	const short m_saved = ibCompileCode::GetCodeStyle();
};

void RunDepth(int n, int& out)
{
	const ibVesCodeStyle style;
	ibCompileCode cc(wxT("test"), wxT("memory"), false);
	const ibString src =
		wxT("Function Depth(n) Public\n")
		wxT("  If n <= 0 Then\n")
		wxT("    Return 0;\n")
		wxT("  EndIf;\n")
		wxT("  Return Depth(n - 1) + 1;\n")
		wxT("EndFunction\n");
	if (!cc.Compile(src))
		throw std::runtime_error("Depth did not compile");
	const auto puHolder = std::make_shared<ibProcUnit>();
	ibProcUnit& pu = *puHolder;
	pu.Execute(cc.m_cByteCode);
	ibValue ret;
	ibValue arg(n);
	pu.CallAsFunc(wxT("Depth"), ret, arg);
	out = static_cast<int>(ret.GetInteger());
}

ibString Parens(int n)
{
	ibString expr = wxT("1");
	for (int i = 0; i < n; ++i)
		expr = wxT("(") + expr + wxT(")");
	return wxT("Function Nest() Public\n  Return ") + expr + wxT(";\nEndFunction\n");
}

std::string NestedObjects(int depth)
{
	std::string open;
	std::string close;
	open.reserve(static_cast<std::size_t>(depth) * 5);
	close.reserve(static_cast<std::size_t>(depth));
	for (int i = 0; i < depth; ++i) {
		open += "{\"a\":";
		close += '}';
	}
	return open + '0' + close;
}

void ReadJson(const std::string& json)
{
	std::vector<char> bytes(json.begin(), json.end());
	ibReaderMemory reader(bytes.data(), static_cast<int>(bytes.size()));
	ibDataNode root;
	ibJsonProvider provider;
	if (!provider.Read(reader, root))
		throw std::runtime_error("JSON read returned false");
}

} // namespace

TEST(FiberStack, StackRemaining_OnAFiber_IsInsideTheReserve)
{
	std::size_t left = 0;
	RunOnFiber([&] { left = ibFiber::StackRemaining(); });
	EXPECT_GT(left, ibFiber::kStackSlack);
	EXPECT_LT(left, ibFiber::kStackReserve);
}

// 200 is inside MAX_REC_COUNT. Depth(200) is 201 frames and the guard
// refuses on the frame after that, so this is the deepest call the
// counter still allows. It has to return: a stack check that fired
// earlier would be a different limit than the one a script sees.
TEST(FiberStack, Recursion_UnderTheGuard_Returns)
{
	int got = -1;
	RunOnFiber([&] { RunDepth(200, got); });
	EXPECT_EQ(got, 200);
}

void ExpectCleanInterpreter()
{
	// The refusal unwound. A catch that swallowed the overflow would
	// leave the depth and a run context pointing at a frame that is gone.
	ibProcUnitState* const state = ibSession::PUStateOf(ibSession::Current());
	ASSERT_NE(state, nullptr);
	EXPECT_EQ(state->m_recCount, 0);
	EXPECT_EQ(state->GetCountRunContext(), 0u);
}

TEST(FiberStack, Recursion_PastTheGuard_Raises)
{
	const ibString why = Refusal([&] {
		int ignored = 0;
		RunDepth(400, ignored);
	});
	EXPECT_NE(why.Find(wxT("recursive")), wxNOT_FOUND) << why.ToStdString();
	ExpectCleanInterpreter();
}

// A reserve that cannot hold 200 frames used to die on the guard page.
// The same refusal, reached early, is what a tight fiber must do.
TEST(FiberStack, Recursion_OnATightReserve_Raises)
{
	// BELOW THE DEPTH COUNTER, AND HOW FAR BELOW IS THE BUILD'S. A reserve whose 200 frames fit reaches the count first,
	// and the refusal then says "recursive" and proves nothing about StackLow: 1 MB does in any Release, and 384 KB
	// does in an arm64 Release (#782), whose frames are under 1.3 KB. So the reserve narrows until the stack refuses
	// first - 384 KB is already tight in Debug - and every one of them still runs a shallow call, so the refusal is
	// the depth's, not a fiber too small to start. At 160 KB, 32 KB above the slack, no build fits 200 frames.
	ibString why;
	for (std::size_t tight = 384u * 1024u; tight > ibFiber::kStackSlack; tight -= 32u * 1024u) {
		int shallow = -1;
		RunOnFiber([&] { RunDepth(4, shallow); }, tight);
		ASSERT_EQ(shallow, 4) << "reserve " << tight;

		why = Refusal([&] {
			int ignored = 0;
			RunDepth(400, ignored);
		}, tight);
		if (why.Find(wxT("recursive")) == wxNOT_FOUND)
			break;
	}
	EXPECT_NE(why.Find(wxT("native stack")), wxNOT_FOUND) << why.ToStdString();
	ExpectCleanInterpreter();
}

TEST(FiberStack, AQueryNestedPastTheStack_Raises)
{
	ibString expr = wxT("1");
	for (int i = 0; i < 400; ++i)
		expr = wxT("(") + expr + wxT(")");
	const ibString query = wxT("SELECT ") + expr;
	const ibString why = Refusal([&] {
		ibQueryParser parser;
		parser.Parse(query);
	}, 256u * 1024u);
	EXPECT_NE(why.Find(wxT("stack")), wxNOT_FOUND) << why.ToStdString();
}

TEST(FiberStack, ABinaryValueNestedPastTheStack_Raises)
{
	ibDataNode root;
	ibDataNode* cursor = &root;
	for (int i = 0; i < 8; ++i)
		cursor = &cursor->AddChild(1, i);
	ibWriterMemory writer;
	ASSERT_TRUE(ibBinaryProvider().Write(root, writer));
	const ibMemoryBuffer blob = writer.buffer();

	// The same bytes on the ordinary reserve. The refusal below is the
	// reserve, not a document the reader cannot read.
	RunOnFiber([&] {
		ibDataNode read;
		ibReaderMemory reader(blob);
		ASSERT_TRUE(ibBinaryProvider().Read(reader, read));
	});

	// Below kStackSlack, so the first nested read is already low.
	const ibString why = Refusal([&] {
		ibDataNode read;
		ibReaderMemory reader(blob);
		ibBinaryProvider().Read(reader, read);
	}, 64u * 1024u);
	EXPECT_NE(why.Find(wxT("stack")), wxNOT_FOUND) << why.ToStdString();
}

// 399 parentheses sit on the ceiling (the check is depth > 400, and the
// return's own frame is the extra one). It has to compile.
TEST(FiberStack, Expression_UnderTheCeiling_Compiles)
{
	bool compiled = false;
	RunOnFiber([&] {
		const ibVesCodeStyle style;
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		compiled = cc.Compile(Parens(399));
	});
	EXPECT_TRUE(compiled);
}

TEST(FiberStack, Expression_PastTheCeiling_Raises)
{
	const ibString why = Refusal([&] {
		const ibVesCodeStyle style;
		ibCompileCode cc(wxT("test"), wxT("memory"), false);
		cc.Compile(Parens(450));
	});
	EXPECT_NE(why.Find(wxT("nested")), wxNOT_FOUND) << why.ToStdString();
}

TEST(FiberStack, Json_ShallowOnAFiber_Reads)
{
	bool read = false;
	RunOnFiber([&] {
		ReadJson(NestedObjects(32));
		read = true;
	});
	EXPECT_TRUE(read);
}

TEST(FiberStack, Json_DeeperThanTheStack_Raises)
{
	// Whichever comes first refuses: the depth count (kMaxNesting) or a reserve
	// that runs out before it — which one depends on how heavy a level of the
	// descent is on this build. Both raise, and both say the text is too deep.
	ibString why;
	try {
		RunOnFiber([&] {
			const std::string json = NestedObjects(100000);
			std::vector<char> bytes(json.begin(), json.end());
			ibReaderMemory reader(bytes.data(), static_cast<int>(bytes.size()));
			ibDataNode root;
			ibJsonProvider provider;
			provider.Read(reader, root);
		}, 256u * 1024u);
	}
	catch (const ibBackendException& err) {
		why = err.GetErrorDescription();
	}
	catch (const ibCoreException& err) {
		why = err.GetErrorDescription();
	}
	EXPECT_NE(why.Find(wxT("nested deeper than")), wxNOT_FOUND) << why.ToStdString();
}
