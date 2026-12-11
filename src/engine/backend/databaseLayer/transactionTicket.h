////////////////////////////////////////////////////////////////////////////
//	ibTransactionTicket — what lives until a transaction ends (ibDatabaseLayer::AddTicket). The transaction keeps
//	its tickets and lets them go once the outermost Commit or RollBack has resolved, whichever it was; L2 knows
//	nothing of what a ticket holds — a lock's rows (ibLockHandle) go in its destructor. How it ended, it tells them
//	first (Commit / RollBack): a reference that read a rolled-back row reads it again (ibReferenceTicket).
////////////////////////////////////////////////////////////////////////////

#ifndef _IB_TRANSACTION_TICKET_H_
#define _IB_TRANSACTION_TICKET_H_

#include "backend/backend.h"

class BACKEND_API ibTransactionTicket
{
public:
	virtual ~ibTransactionTicket() = default;

	// The transaction ended: committed — told after the driver's commit, a refused one tells nothing, the transaction
	// stays open for its owner to roll back; rolled back — told before the driver's rollback, so a refusal there tells
	// it too. Neither throws: the end of a transaction is not to be stopped by a ticket. No ticket acts on a commit yet.
	virtual void Commit() {}
	virtual void RollBack() {}
};

#endif // _IB_TRANSACTION_TICKET_H_
