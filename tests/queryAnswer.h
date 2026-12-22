#ifndef __TESTS_QUERY_ANSWER_H__
#define __TESTS_QUERY_ANSWER_H__

// An output of a statement's answer, by the name the query gives it — read off the row the result stands on as its
// schema says, the way a script's selection reads it (valueQuery.cpp). Asked of the result by name alone, a plain field
// answers empty: a name is the backing's own only where the statement published it under one.

#include <gtest/gtest.h>

#include "backend/query/dataQueryBuilder.h"
#include "backend/query/queryLowering.h"

inline ibValue AnswerOf(const ibQueryLowering::ibQueryPackageResult& answer, const ibString& output)
{
	for (const ibQueryLowering::ibQueryOutputColumn& column : answer.m_schema)
		if (column.m_name.IsSameAs(output, false)) {
			if (!column.m_objectPrefix.IsEmpty() && column.m_col != nullptr)
				return answer.m_result->GetColumn(column.m_objectPrefix, column.m_col);
			return column.m_byAlias ? answer.m_result->GetColumn(column.m_alias) : answer.m_result->GetValue(column.m_col);
		}
	ADD_FAILURE() << "the query has no output " << output.ToStdString();
	return ibValue();
}

#endif
