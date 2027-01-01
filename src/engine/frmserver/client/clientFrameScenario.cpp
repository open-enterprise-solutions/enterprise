#include "clientFrameScenario.h"

#include "clientChildFrame.h"
#include "core/diagnostics/journal.h"
#include "core/serialize/dataBuilder.h"

bool ibClientFrameScenario::DoRequest(const ibDataNode& request, ibDataNode& /*response*/)
{
	// Said, so that a test that came out wrong for want of an answer can be told from one that is wrong.
	ibJournalInfo(ibT("testing"), ibT("nobody to answer a request of kind %d: %s"),
		request.GetValue<int>(ibProtocol::ibRequest::Kind),
		request.GetValue<ibString>(ibProtocol::ibRequest::ibMessage::Text));
	return false;
}

void ibClientFrameScenario::RefreshFrame()
{
	for (std::size_t i = 0; i < TabCount(); ++i)
		if (ibView* const view = Tab(i)->GetView()) {
			ibDataNode drawn;
			view->OnDraw(drawn);
		}
}

std::unique_ptr<ibClientFrame> ibClientInstanceScenario::CreateFrame(ibSessionHolder&& holder)
{
	return std::make_unique<ibClientFrameScenario>(std::move(holder), this);
}
