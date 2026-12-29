#ifndef __IB_COMPOSE_EVALUATE_H__
#define __IB_COMPOSE_EVALUATE_H__

////////////////////////////////////////////////////////////////////////////
//	Description : the parameters a report runs with — stated, stored or WORKED OUT
////////////////////////////////////////////////////////////////////////////
//
// ⭐⭐ ONE PLACE, BECAUSE IT HAD TWO AND THEY WERE OBLIGED TO AGREE. A report composed on the screen
// (ibValueDataComposition) and a schema run whole (ibComposeRunSchema) each folded the parameters by itself, with a
// comment pointing at the other, and they had drifted: one adjusted every value to its type, the other only a computed
// one (2026-12-29).
//
// ⚠ NOT IN `backend_composition.{h,cpp}`, though ibStoredValue lives there and looks like a
// neighbour. A DESCRIPTION IS DATA — it is read while an application is still loading — and this
// needs the runtime: a session, a module manager, a ProcUnit, a frame. Putting the two together
// would drag the runtime into the load, which is the mistake that file's own notes are about.

#include "backend/backend.h"
#include "core/description/compositionDescription.h"   // ibParameterDescription

#include <vector>

// EVERY DECLARED PARAMETER'S VALUE, put on the composer (ibDataComposer::GetParameter answers one) — nothing goes back
// into the description, which is data and holds no runtime. Asked as the report is composed, not as it is set up:
// `CurrentDate()` is the day it is built. Of each parameter:
//
//   * what `stated` says of it — a caller varying this one run, over anything the report says — else
//   * an EXPRESSION is worked out where the data is — a date, a rate, an item found by its code, a TABLE a function of the
//     application makes for `FROM &Goods`. It names the others as the query does, `GoodsForReport(&From, &To)`, and they
//     are worked out first, once each; two that name one another are refused;
//   * else the value the reader of the report filled in, else the one stored with it;
//   * and its type is the declared one, else the one its place in the query says (ibParameterTypeOf), else what came out:
//     what a caller stated or an expression came to of another type is refused.
//
// Raises what an expression could not do, in the engine's words and under the parameter's name: a report composed on a
// parameter nobody could work out looks exactly like one with no data.
//
// ⚠ ON THE SESSION'S OWN THREAD, before the read is rented: a tenant has a connection and no runtime (ibJobTenancy).
BACKEND_API void ibEvaluateParameters(class ibDataComposer& composer,
	const std::vector<ibParameterDescription>& parameters, const ibString& queryText,
	const std::vector<ibParameterDescription>& stated = {});

#endif
