#ifndef __COMPOSED_QUERY_COLUMN_H__
#define __COMPOSED_QUERY_COLUMN_H__

// A COLUMN OF ONE SOURCE READ UNDER ANOTHER NAME — a composite's twin (provider/composedQueryable.h, which tells the whole of
// it), and an output a join declared to the server gives under its alias (DeclareNamedResultAsCte). It is the one thing of a
// composite both the provider and the lowering name, so it stands in the face; its bodies are beside the composite's.

#include "backend/query/queryable.h"   // ibBackendQueryable, ibBackendQueryColumn

#include <memory>
#include <vector>

class BACKEND_API ibComposedQueryColumn : public ibBackendQueryColumn
{
public:
	// `origin` — a leaf's column; `leaf` — the leaf it is read from (a union's twin: the first branch); `name` — what
	// it is called in the composite, its fields after it; `id` — the origin's, unless another twin already answers to it;
	// `branches` — a union's twin: the columns of its name in the other branches, whose types it takes on beside the
	// origin's.
	ibComposedQueryColumn(const std::shared_ptr<const ibBackendQueryColumn>& origin,
	                      const std::shared_ptr<const ibBackendQueryable>& leaf, const ibString& name, ibQueryId id,
	                      const std::vector<std::shared_ptr<const ibBackendQueryColumn>>& branches = {});

	const std::shared_ptr<const ibBackendQueryColumn>& Origin() const { return m_origin; }
	const std::shared_ptr<const ibBackendQueryable>&   Leaf()   const { return m_leaf; }

	// IDENTITY and FIELDS — this column's own. Everything else is the origin's, but for a union's TYPE.
	ibQueryId GetColumnId()     const override { return m_id; }
	ibString GetPhysicalName() const override { return m_name; }
	std::vector<ibColumnSlot> DescribeLayout() const override;

	ibString           GetName()          const override { return m_origin->GetName(); }
	ibString           GetSynonym()       const override { return m_origin->GetSynonym(); }
	ibString           GetComment()       const override { return m_origin->GetComment(); }
	ibTypeDescription& GetTypeDesc()      const override { return m_type != nullptr ? *m_type : m_origin->GetTypeDesc(); }
	ibTypeDescription& GetTypeValueDesc() const override { return m_valueType != nullptr ? *m_valueType : m_origin->GetTypeValueDesc(); }
	bool               IsAllowed()        const override { return m_origin->IsAllowed(); }
	bool               IsAvailable()      const override { return m_origin->IsAvailable(); }
	ibPictureDescription GetColumnPicture() const override { return m_origin->GetColumnPicture(); }
	// …a reference's key laid out as a spread is no longer the one field it was, nor is a moment made of other columns'
	// fields: the composite writes it under the twin's name (DescribeLayout).
	Kind               GetColumnKind()    const override {
		return m_origin->IsSyntheticColumn() || (m_type != nullptr && m_origin->IsRawColumn())
			? ibBackendQueryColumn::GetColumnKind() : m_origin->GetColumnKind();
	}
	ibBalanceRole      GetBalanceRole()   const override { return m_origin->GetBalanceRole(); }
	int                GetPeriodRank()    const override { return m_origin->GetPeriodRank(); }
	const ibBackendColumnRawDB* AsRawColumn() const override { return m_type != nullptr ? nullptr : m_origin->AsRawColumn(); }

	// …read under the name it is asked by — the twin's, wherever the composite projected it; a union's of several
	// types as a column of them all.
	bool ReadValue(const ibString& fieldName, const class ibMetaData* metaData,
	               class ibValue& retValue, class ibQueryResult& result, bool createData = false) const override {
		if (m_type != nullptr)
			return ibBackendQueryColumn::ReadValue(fieldName, metaData, retValue, result, createData);
		return m_origin->ReadValue(fieldName, metaData, retValue, result, createData);
	}
	void BindValue(class ibQueryStatement& statement, const class ibMetaData* metaData,
	               const class ibValue& value, int& position) const override {
		if (m_type != nullptr)
			ibBackendQueryColumn::BindValue(statement, metaData, value, position);
		else
			m_origin->BindValue(statement, metaData, value, position);
	}
	// …and its value the same way: a union's of the types of them all, any other as the origin makes it.
	ibValue CreateValue() const override { return m_valueType != nullptr ? ibBackendQueryColumn::CreateValue() : m_origin->CreateValue(); }
	ibValue AdjustValue() const override { return m_valueType != nullptr ? ibBackendQueryColumn::AdjustValue() : m_origin->AdjustValue(); }
	ibValue AdjustValue(const ibValue& varValue) const override {
		return m_valueType != nullptr ? ibBackendQueryColumn::AdjustValue(varValue) : m_origin->AdjustValue(varValue);
	}
	const ibMetaData* GetMetaData() const override { return m_origin->GetMetaData(); }

private:
	std::shared_ptr<const ibBackendQueryColumn> m_origin;
	std::shared_ptr<const ibBackendQueryable>   m_leaf;
	ibString                                    m_name;
	ibQueryId                                    m_id;
	// What a union's output may hold when its branches give it more than the origin's type — null otherwise.
	std::shared_ptr<ibTypeDescription>          m_type;
	std::shared_ptr<ibTypeDescription>          m_valueType;
};

#endif // __COMPOSED_QUERY_COLUMN_H__
