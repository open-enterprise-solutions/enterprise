////////////////////////////////////////////////////////////////////////////
//	Description : the parameters a report runs with, worked out where the data is
////////////////////////////////////////////////////////////////////////////

#include "backend/composition/composeEvaluate.h"

#include "backend/backend_composition.h"         // ibStoredValue — what was stored, as a value
#include "backend/backend_diagnostic.h"          // ibFailureToCaller — who says that a function failed, and where (ibPlacedErrorText)
#include "backend/composition/dataComposer.h"    // the composer they are put on, and what its reader filled in
#include "backend/compiler/scriptCheck.h"        // ibExpressionToFunction — an expression over the others it names
#include "backend/query/queryConstructorModel.h" // ibQueryParameterTypesOfText — a parameter's type by its place
#include "backend/system/value/valueType.h"      // AdjustValue — the declared type wins
#include "core/query/queryLexer.h"               // ibQueryLexer::ParamNames — the others an expression names
#include "backend/session/session.h"             // the session whose root this evaluates against
#include "backend/moduleManager/moduleManager.h" // …where its ProcUnit lives
#include "backend/compiler/procUnit.h"           // …and Evaluate itself
#include "backend/compiler/procUnitState.h"      // GetCurrentRunContext — the caller's own frame
#include "backend/compiler/procContext.h"        // ibRunContext — the frame it is given

#include <algorithm>
#include <functional>
#include <map>

namespace {

// Work `expression` out where the data is — as a function of the parameters it names (ibExpressionToFunction), called with
// `arguments` — and answer whether it produced anything.
//
// False means it could NOT be evaluated, and `produced` then carries the reason as a string — a
// caller must refuse rather than carry on: an expression that failed and an expression that
// legitimately came out empty are the same emptiness afterwards.
//
// `metaData` is the application to fall back on when there is no runtime root — the studio's
// edit manager compiles against it (ibSession::EditModuleManagerFor). It may be null.
bool EvaluateInRoot(const ibString& expression, std::vector<ibValue> arguments, ibValue& produced, const ibMetaData* metaData)
{
	const ibString function = ibExpressionToFunction(expression);

	// ⭐ MADE AS A WATCH, CALLED AS WORK. The making runs nothing of the application, and a watch is kept by the frame it was
	// made in: the call finds its module there, and the report composed again finds it compiled. The call is ordinary code,
	// in the mode of whoever composes. The whole of it ran as a watch, which changes nothing — a function could not clear
	// the table it was filling nor read what its own `except` had caught, and nothing said so (2026-12-29).
	const auto call = [&arguments, &produced](bool made) {
		if (!made)
			return false;   // `produced` says why
		// …and what fails in it is said by whoever asked for the report, with the parameter's name: the button over the
		// sheet, an assistant in its answer.
		const ibFailureToCaller failureToCaller(ibSession::Current());
		ibValue callee = produced;
		std::vector<ibValue*> given;
		for (ibValue& argument : arguments)
			given.push_back(&argument);
		try {
			return InvokeLambda(callee, given.data(), static_cast<long>(given.size()), produced);
		}
		catch (const ibBackendInterruptException&) {
			throw;   // stopped, not failed
		}
		catch (const ibBackendScriptException& error) {   // with its place, as a background job says it; the expression itself is no module
			produced = ibValue(error.GetErrorModule().IsEmpty() ? error.GetErrorDescription()
				: ibPlacedErrorText(error.GetErrorDescription(), error.GetErrorModule(), error.GetErrorLine()));
			return false;
		}
		catch (const ibCoreException& error) {
			produced = ibValue(error.GetErrorDescription());
			return false;
		}
	};

	// INSIDE RUNNING CODE THE CALLER'S OWN FRAME IS THE TRUTHFUL ONE — the same rule the built-in
	// Evaluate follows. An expression written on a report opened from a module means what it means
	// where that module stands.
	if (ibProcUnitState* const state = ibSession::GetPUState()) {
		if (ibRunContext* const current = state->GetCurrentRunContext())
			return call(ibProcUnit::Evaluate(function, current, produced, false));
	}

	ibSession* const session = ibSession::Current();

	// ⭐⭐ ASKED OF THE SESSION, WHICH OWNS THE ROOT. `EvaluateInRoot` runs the expression against the
	// root's own frame and answers with a value; the frame itself never comes out here (session.h
	// carries the why). That scope is the whole point of a computed parameter: `Catalogs`,
	// `Documents`, every shared module and the platform's own functions are names on the root, and
	// none of them is expressible in a query.
	//
	// 🛑 TWO WRONG SHAPES WERE TRIED HERE FIRST, and they fail at opposite ends. A BARE ibRunContext
	// carrying the root's ProcUnit has the bytecode and no slots — every global lands in a frame of
	// none ("Outer frame not bound at depth 1 / idx 7 (the frame holds 0 slots)", and the count was
	// describing the caller's own empty frame). The session's LAMBDA RUNTIME, which borrows the
	// root's scope, has the slots and no bytecode of its own — `ibCompileEval` reads the host
	// bytecode straight off the context, so nothing compiled at all and every expression came back
	// "compile failed", including one made of built-ins. An evaluation needs both halves, and only
	// the root's own frame has them.
	if (session != nullptr && session->GetManagerModule() != nullptr)
		return call(session->EvaluateInRoot(function, produced));

	// ⭐⭐ AND IN THE STUDIO THE ROOT IS THE EDIT MANAGER. There is no runtime root there, and this used to answer "true,
	// produced nothing": success with an empty value, which the caller cannot tell from an expression
	// that legitimately evaluated to nothing. So a composer's parameter expression was silently
	// ignored for everyone building a report, which is precisely where it is written (Max,
	// 2026-09-01: *"look at how the expression in a report works — there is exactly the same
	// problem"*).
	std::shared_ptr<ibProcUnit> editUnit;
	if (ibValueModuleManager* const editManager = ibSession::EditModuleManagerFor(metaData))
		editUnit = editManager->GetProcUnit();

	// ⚠ NO RUNTIME, NO PRETENDING. Answering "true, produced nothing" is indistinguishable from an
	// expression that legitimately evaluated to empty — which is how a computed parameter comes to be
	// silently ignored and the report merely look wrong.
	if (!editUnit) {
		produced = ibValue(ibString(_("there is no runtime in this process to evaluate against")));
		return false;
	}

	ibRunContext editFrame;
	editFrame.SetProcUnit(editUnit.get());
	return call(ibProcUnit::Evaluate(function, &editFrame, produced, false));
}

} // namespace

void ibEvaluateParameters(ibDataComposer& composer,
	const std::vector<ibParameterDescription>& parameters, const ibString& queryText,
	const std::vector<ibParameterDescription>& stated)
{
	const ibMetaData* const metaData = composer.GetMetaData();
	const std::map<ibString, ibTypeDescription> places = ibQueryParameterTypesOfText(queryText, metaData);
	std::map<ibString, ibValue> settled;
	std::vector<ibString> evaluating;   // whose expressions are being worked out, the outermost first

	const auto find = [](const std::vector<ibParameterDescription>& among, const ibString& name) -> const ibParameterDescription* {
		for (const ibParameterDescription& parameter : among)
			if (parameter.m_name.IsSameAs(name, false))
				return &parameter;
		return nullptr;
	};

	const std::function<ibValue(const ibParameterDescription&)> settle = [&](const ibParameterDescription& parameter) {
		if (const auto known = settled.find(parameter.m_name); known != settled.end())
			return known->second;

		const ibParameterDescription* const ours = find(stated, parameter.m_name);
		const ibString& expression = ours != nullptr ? ours->m_expression : parameter.m_expression;
		// THE DECLARED TYPE WINS when there is one — that is what declaring it is FOR — then its place in the query
		// (ibParameterTypeOf). With neither, the value decides: a parameter has no type of its own until somebody gives it one.
		ibTypeDescription target = ibParameterTypeOf(parameter, places);
		ibValue value;
		if (expression.IsEmpty()) {
			// ⭐⭐ THE READER'S VALUE WINS, PARAMETER BY PARAMETER. The author declares every parameter and
			// offers some of them ("For user"); what the person running the report put beside one of those
			// is what the query is given. Asked by NAME rather than section-wide, because a reader who
			// filled in a period said nothing about any other parameter (Max, 2026-08-29).
			//
			// ⭐ AND HERE THE STORED NODE BECOMES A RUNTIME VALUE. The schema holds what was written; the
			// composer is running by now, with every metaobject in place, which is the moment a reference
			// can be built truthfully — and the only moment it should be built at all.
			const ibParameterDescription* const theirs = find(composer.GetCurrentParameters(), parameter.m_name);
			value = ibStoredValue(ours != nullptr ? ours->m_value : theirs != nullptr ? theirs->m_value : parameter.m_value, metaData);
		}
		else {
			evaluating.push_back(parameter.m_name);
			std::vector<ibValue> given;
			for (const ibString& name : ibQueryLexer::ParamNames(expression)) {
				const ibParameterDescription* const other = find(parameters, name);
				if (other == nullptr)
					ibBackendRuntimeException::Error(_("Parameter '%s' is worked out from '&%s', and there is no such parameter"),
						parameter.m_name, name);
				if (std::find(evaluating.begin(), evaluating.end(), other->m_name) != evaluating.end())
					ibBackendRuntimeException::Error(_("Parameter '%s' is worked out from '&%s', which is worked out from it"),
						parameter.m_name, name);
				given.push_back(settle(*other));
			}

			// ⭐ THE DOOR IS THE LANGUAGE'S OWN (Max, 2026-08-19), so a parameter may be anything the language can say. It is
			// legitimate here and not in a computed field for one reason — it runs ONCE, before the query, and what reaches
			// the query is a plain value or a table; a scripted field would run per row.
			//
			// ⭐⭐ A BROKEN EXPRESSION STOPS THE READ AND SAYS SO — in the engine's own words, under the name of the
			// parameter that could not be worked out.
			if (!EvaluateInRoot(expression, std::move(given), value, metaData))
				ibBackendRuntimeException::Error(_("Parameter '%s' could not be evaluated: %s"), parameter.m_name, value.GetString());
			evaluating.pop_back();
		}

		// ⭐ …AND THE PARAMETER TAKES WHAT THIS RUN GIVES IT OR REFUSES IT — a value a caller stated, what an expression came to —
		// as a variable of a declared type does (OPER_SET_TYPE): `FROM &Goods` takes a table and nothing else (Max, 2026-12-29:
		// "the table checks itself whether it can take it"). Made to fit, a number was an empty table, a word an empty
		// periodicity, a date written as text no date at all, and the report was composed on them. (What was stored was of the
		// parameter's type when it was stored; it is made to fit the one it has now.)
		//
		// 🛑 ASKED BEFORE THE CONVERSION, AND ABOUT THE TYPE — not after it, and not about emptiness: FALSE is an empty Boolean
		// and 0 an empty number (Max, 2026-09-06), so emptiness cannot tell a failed conversion from a legitimate value.
		if ((ours != nullptr || !expression.IsEmpty()) && target.GetClsidCount() > 0 && !value.IsEmpty()
		    && !ibValueTypeDescription::AllowValue(target, value.GetClassType(), metaData))
			ibBackendRuntimeException::Error(_("'%s' holds '%s', and a value of type '%s' does not fit it"),
				parameter.m_name, ibValueTypeDescription(target).GetString(), value.GetClassName());

		if (target.GetClsidCount() == 0 && !value.IsEmpty())
			target.SetDefaultMetaType(value.GetClassType());
		if (target.GetClsidCount() > 0)
			value = ibValueTypeDescription::AdjustValue(target, value, metaData);

		composer.Parameter(parameter.m_name, value);
		settled[parameter.m_name] = value;
		return value;
	};

	for (const ibParameterDescription& parameter : parameters)
		if (!parameter.m_name.IsEmpty())
			settle(parameter);
}
