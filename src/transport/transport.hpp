#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace duckdb_qdrant {

using Clock = std::chrono::steady_clock;

struct CallOptions {
	//! The request fails with Failure::Timeout once this passes.
	Clock::time_point deadline;
	//! The receive aborts (Failure::TooLarge) once the body would pass this.
	size_t max_response_bytes = 0;
	//! Polled while the request runs; true closes the socket (Failure::Cancelled).
	std::function<bool()> cancelled;
	//! Held until the request's socket work has ended, which may be after Post returned (at the deadline or
	//! on cancellation the caller returns at once): the caller's limiter slot.
	std::shared_ptr<void> lease;
};

//! Proxy: DUCKDB_QDRANT_PROXY is invalid (no request is sent), or the proxy refused the request (its CONNECT answer
//! was not 200, or it asked for credentials or refused the ones configured).
enum class Failure { None, Connect, Timeout, Cancelled, TooLarge, Redirect, Tls, Proxy, Other };
const char *FailureName(Failure failure);

struct TransportResult {
	Failure failure = Failure::None;
	//! The HTTP status when a response arrived (also for Failure::Redirect).
	int status = 0;
	std::string body;
	//! Privileged detail (library error text); never shown to a tenant.
	std::string detail;
};

//! DUCKDB_QDRANT_PROXY: the forward proxy every Qdrant request goes through, http://host:port. https requests are
//! tunnelled with CONNECT, so TLS stays end to end and the proxy sees only the host and port; plain http requests
//! are forwarded in absolute form, so the proxy sees them whole, the api-key header included.
constexpr const char *kProxyEnv = "DUCKDB_QDRANT_PROXY";
//! DUCKDB_QDRANT_PROXY_AUTH_FILE: a file holding the proxy's Basic credentials, one line user:password. Never in a
//! variable: a node's environment is readable by its SQL users, and core strips only secret-looking names.
//! Proxy-Authorization goes only to the proxy: on the CONNECT for https, never inside the tunnel.
constexpr const char *kProxyAuthFileEnv = "DUCKDB_QDRANT_PROXY_AUTH_FILE";
constexpr size_t kMaxProxyAuthBytes = 4096;

struct ProxySetting {
	//! Direct: unset or blank. Through: a valid http://host:port, with credentials when the auth file gives some.
	//! Invalid: anything else; every request then fails with Failure::Proxy, so a typo never sends requests around
	//! the proxy, nor without its credentials.
	enum class Kind { Direct, Through, Invalid };
	Kind kind = Kind::Direct;
	std::string host;
	int port = 0;
	//! Through with credentials: user not empty. Secrets: never logged or put in a detail.
	std::string user;
	std::string password;
	//! Invalid: why, naming variables only, never a value.
	std::string reason;
};

//! The setting a DUCKDB_QDRANT_PROXY value names (null is unset), without credentials. The value is trimmed; a valid
//! one is http://host:port with the endpoint rules' lowercase host, an explicit port and nothing after it (no
//! user:password@ either).
ProxySetting ParseProxy(const char *value);

//! An auth file's content: one line user:password (a trailing line ending dropped), the user not empty, no
//! control character; the password is everything after the first colon.
bool ParseProxyAuth(std::string content, std::string &user, std::string &password);

//! DUCKDB_QDRANT_PROXY with DUCKDB_QDRANT_PROXY_AUTH_FILE's credentials, the file read now (at most
//! kMaxProxyAuthBytes). An auth file set without a proxy, unreadable or not user:password is Invalid.
ProxySetting ProxyFromEnv();

//! One endpoint's POST of a JSON body. Implementations never follow redirects; for an https endpoint they always
//! verify the server certificate (http has no TLS).
class Transport {
public:
	virtual ~Transport() = default;
	virtual TransportResult Post(const std::string &path, const std::string &body, const CallOptions &options) = 0;
};

//! cpp-httplib to `endpoint` (an accepted http(s)://host[:port][/path] endpoint), header api-key, its base path
//! prefixed to every request path. https: OpenSSL, trusting the first readable known system CA bundle plus
//! `ca_file`'s certificates when not empty. http: no TLS (`ca_file` unused). Through `proxy` when it is one.
std::unique_ptr<Transport> MakeHttpTransport(const std::string &endpoint, const std::string &api_key,
                                             const std::string &ca_file, const ProxySetting &proxy = ProxySetting());

//! The node's transport: MakeHttpTransport with DUCKDB_QDRANT_CA_FILE and ProxyFromEnv, or the testing override.
std::unique_ptr<Transport> MakeTransport(const std::string &endpoint, const std::string &api_key);

#ifdef DUCKDB_QDRANT_TESTING
using TransportFactory = std::function<std::unique_ptr<Transport>(const std::string &endpoint, const std::string &api_key)>;
//! Test builds only: every later MakeTransport uses `factory` (nullptr restores the real transport).
void SetTransportFactoryForTesting(TransportFactory factory);
//! Test builds only: appends `line` to the file named by DUCKDB_QDRANT_TEST_REQUEST_LOG, when set.
void AppendRequestLog(const std::string &line);
#endif

} // namespace duckdb_qdrant
