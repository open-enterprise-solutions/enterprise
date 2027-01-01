#ifndef __RUNTIME_ACCESS_POLICY_H__
#define __RUNTIME_ACCESS_POLICY_H__

#include "backend/backend_core.h"

#include <memory>

// WHAT THE ROLES OF A SESSION'S USER LET IT READ AND WRITE — the policy the query door asks before every statement (ibAccessPolicy,
// query/dataQueryBuilder.h): each table by its own right, its rows by what the roles' modules lay on them. Of that application, whose
// role modules have to be live: made once the session's modules run (ibSession::CompileRoot), and the session only holds it.
std::unique_ptr<class ibAccessPolicy> ibCreateRuntimeAccessPolicy(class ibSession* session, const class ibMetaData* metaData);

#endif
