////////////////////////////////////////////////////////////////////////////
//	Description : a request to an HTTP service of the application, answered
////////////////////////////////////////////////////////////////////////////

#include "httpServiceCall.h"

#include "backend/appData.h"
#include "backend/backend_exception.h"
#include "backend/logger/logger.h"                       // what went wrong in a handler, where an administrator reads it
#include "backend/metaCollection/metaHttpServiceObject.h"
#include "backend/metadataApplication.h"
#include "backend/moduleManager/moduleManager.h"         // ibValueModuleManagerRuntimeApplication::FindSharedModule
#include "backend/served/servedKind.h"                   // the kind this file registers
#include "backend/session/session.h"
#include "backend/session/sessionException.h"            // a login told to wait
#include "backend/session/sessionRegistry.h"             // CreateSession<T> — its body; Attach, NotifyAuthenticated
#include "backend/system/value/valueHttp.h"              // HTTPServiceRequest, HTTPServiceResponse

#include "core/utils/base64.h"                           // the user and the password of Basic

namespace {

ibHttpResponse Status(int status)
{
	ibHttpResponse response;
	response.m_status = status;
	return response;
}

// NOBODY LET IN — and the scheme to try, under the platform's own realm: what the base is called is not a stranger's
// to read.
ibHttpResponse Unauthorized()
{
	ibHttpResponse refused = Status(401);
	refused.m_headers.emplace_back("WWW-Authenticate", "Basic realm=\"OES\", charset=\"UTF-8\"");
	return refused;
}

// WHO IS ASKING — `Authorization: Basic` (RFC 7617: base64 of the UTF-8 of "user:password"); nothing, or another
// scheme, is nobody.
void ReadCredentials(const ibHttpRequest& request, ibString& user, ibString& password)
{
	const std::string authorization = request.GetHeader("authorization");
	if (authorization.compare(0, 6, "Basic ") != 0)
		return;
	ibMemoryBuffer decoded;
	if (!ibBase64::Read(ibString::FromUTF8(authorization.substr(6)), decoded))
		return;
	const ibString pair = ibString::FromUTF8(static_cast<const char*>(decoded.GetData()), decoded.GetDataLen());
	const int colon = pair.Find(ibT(':'));
	if (colon == ibNOT_FOUND)
		return;
	user = pair.Left(colon);
	password = pair.Mid(colon + 1);
}

// THE SERVICE AN ENTRY NAMES, in that application — null when it is not there: deleted, or not an HTTP service.
const ibValueMetaObjectHttpService* FindService(const ibMetaDataApplicationBase* metaData, const ibGuid& service)
{
	return metaData != nullptr ? metaData->FindAnyObjectByFilter<ibValueMetaObjectHttpService>(service, g_metaHttpServiceCLSID) : nullptr;
}

// The handler called — on the session's worker, in the session's application: the one the service and its method
// were found in (Answer); `rest` and `parameters` what the template made of the path.
ibHttpResponse Run(ibSession* session, const ibValueMetaObjectHttpService* service, const ibValueMetaObjectHttpServiceMethod* method,
	const ibHttpRequest& request, const ibString& prefix, const ibString& rest, const std::vector<std::pair<ibString, ibString>>& parameters)
{
	// EVERY REFUSAL BELOW THROWS: the caller is told 500 and the journal why.
	ibValueModuleManagerRuntimeApplication* const manager = session->GetManagerModule();
	if (manager == nullptr)
		ibBackendException::Error(_("the session has no runtime"));
	ibValueModuleManager::ibValueModuleUnit* const unit = manager->FindSharedModule(service->GetServiceModule());
	if (unit == nullptr)
		ibBackendException::Error(_("the module of the HTTP service '%s' is not registered in this session"), service->GetName());

	const ibValuePtr<ibValueHttpServiceRequest> asked(new ibValueHttpServiceRequest(request, prefix, rest, parameters));
	ibValue given = asked, answer;
	unit->ExecAsFunc(method->GetHandler(), answer, given);

	// No answer — a handler that returned none, and as well one the module has no function for: the call finds no
	// function and says nothing, so the sentence names both.
	ibValueHttpServiceResponse* response = nullptr;
	if (!answer.ConvertToValue(response) || response == nullptr)
		ibBackendException::Error(_("the handler '%s' of the HTTP service '%s' gave no HTTPServiceResponse - a function of that name in the service module returns one"),
			method->GetHandler(), service->GetName());
	return response->ToResponse();
}

// THE KIND — an entry names its service by its object; the application offers each service it declares at
// es/<RootURL>.
class ibServedHttpService : public ibServedKind {
public:

	virtual ibHttpResponse Answer(const ibServedAddress& address, const ibHttpRequest& request, const ibString& prefix) const override
	{
		return ibHttpServiceCall::Answer(ibApplicationInstance::Get(false), address.m_object, request, prefix);
	}

	virtual void Check(const ibServedAddress& address) const override
	{
		if (FindService(ibApplicationInstance::GetActiveMetaData(), address.m_object) == nullptr)
			ibBackendException::Error(_("The web address %s '%s' is not registered: the application has no HTTP service %s."),
				address.m_kind, address.m_path, address.m_object.str());
	}

	virtual std::vector<ibServedAddress> Offer() const override
	{
		std::vector<ibServedAddress> offers;
		const ibMetaDataApplicationBase* const metaData = ibApplicationInstance::GetActiveMetaData();
		if (metaData == nullptr)
			return offers;
		for (const ibValueMetaObject* candidate : metaData->GetAnyArrayObject(g_metaHttpServiceCLSID)) {
			if (candidate->IsDeleted())
				continue;
			const ibValueMetaObjectHttpService* const service = static_cast<const ibValueMetaObjectHttpService*>(candidate);
			ibServedAddress offer;
			offer.m_kind = ibT("HTTPService");
			offer.m_path = service->GetServedPath();
			offer.m_object = service->GetGuid().GetGuid();
			offers.push_back(std::move(offer));
		}
		return offers;
	}
};

} // namespace

ibHttpResponse ibHttpServiceCall::Answer(ibApplicationInstance* applicationInstance, const ibGuid& object,
	const ibHttpRequest& request, const ibString& prefix)
{
	ibSessionRegistry* const registry = ibApplicationInstance::GetSessionRegistry(applicationInstance);
	if (applicationInstance == nullptr || registry == nullptr)
		return Status(503);

	// A SESSION OF ITS OWN, for this request alone — its row in Active Users while it works, and gone with the holder.
	ibSessionHolder holder = applicationInstance->CreateSession<ibSession>(ibSessionKind::HttpService,
		ibGuid(ibGuid::newGuid()).str(), request.m_address);
	if (!holder)
		return Status(503);
	ibSession* const session = holder.Get();

	ibString user, password;
	ReadCredentials(request, user, password);

	ibHttpResponse response;
	try {
		// ⭐ ON THE SESSION'S OWN WORKER — the caller let in, the session brought up (its runtime built, the application's
		// session module run), then the handler: everything a session does runs on its worker.
		session->Submit([&]() {
			// ⭐ WHO IS ASKING, FIRST — let in by name and password and brought up as every login is
			// (ibSessionRegistry::Attach: the check, held back a while after a refused one, the row, the start): a caller
			// not let in is answered before whatever it asked for is looked up.
			if (!registry->Attach(session, user, password)) {
				response = Unauthorized();
				return;
			}

			// ⭐ WHAT ANSWERS IT — the service by the entry's object, the template by the rest of the path, the method by the
			// request's, in the application the session took (held by it while the request lasts).
			ibMetaDataApplicationBase* const metaData = session->GetMetaData();
			if (metaData == nullptr) {
				response = Status(503);
				return;
			}
			const ibValueMetaObjectHttpService* const service = FindService(metaData, object);
			if (service == nullptr) {
				response = Status(404);
				return;
			}
			// /trade/es/desk/Transfer/12 — the rest after the entry's path: /Transfer/12.
			const ibString path = ibString::FromUTF8(request.m_path);
			if (path.length() < prefix.length()) {
				response = Status(404);
				return;
			}
			const ibString rest = path.Mid(prefix.length());
			std::vector<std::pair<ibString, ibString>> parameters;
			const ibValueMetaObjectUrlTemplate* const urlTemplate = service->FindTemplate(rest, parameters);
			if (urlTemplate == nullptr) {
				response = Status(404);
				return;
			}
			const ibValueMetaObjectHttpServiceMethod* const method = urlTemplate->FindHttpMethod(request.m_method);
			if (method == nullptr) {
				response = Status(405);
				response.m_headers.emplace_back("Allow", urlTemplate->GetAllowed());
				return;
			}

			// ⭐ AND MAY IT CALL FROM OUTSIDE — the External connection right, asked of the roles the session folded as
			// every right is: the password said who it is, the right says it may call. A base with no users keeps nobody out.
			if (!metaData->AccessRight_ExternalConnection()) {
				response = Status(403);
				return;
			}
			response = Run(session, service, method, request, prefix, rest, parameters);
		}).get();
	}
	// A login told to wait, or one the registry did not write: the server's state, not the application's code.
	catch (const ibBackendSessionException& err) {
		return Status(err.GetKind() == ibBackendSessionException::Kind::LoginThrottled ? 429 : 503);
	}
	catch (const ibCoreException& err) {
		// The application's code talking: said where an administrator reads it, and the caller told no more than 500.
		if (ibLogger* const log = ibApplicationInstance::GetLogger(applicationInstance))
			log->Error(ibT("http"), ibT("failed"), ibString::Format(_("HTTP service %s %s: %s"),
				ibString::FromUTF8(request.m_method), ibString::FromUTF8(request.m_path), err.GetErrorDescription()));
		return Status(500);
	}
	return response;
}

SERVED_KIND_REGISTER(ibServedHttpService, "HTTPService");
