#include "transport/transport.hpp"

#include "catalog/config.hpp"

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <mutex>
#ifdef _WIN32
#if defined(DUCKDB_QDRANT_TESTING)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#else
#include <unistd.h>
#endif

namespace duckdb_qdrant {

const char *FailureName(Failure failure) {
	switch (failure) {
	case Failure::None:
		return "none";
	case Failure::Connect:
		return "connect";
	case Failure::Timeout:
		return "timeout";
	case Failure::Cancelled:
		return "cancelled";
	case Failure::TooLarge:
		return "too_large";
	case Failure::Redirect:
		return "redirect";
	case Failure::Tls:
		return "tls";
	case Failure::Proxy:
		return "proxy";
	case Failure::Other:
		return "other";
	}
	return "other";
}

ProxySetting ParseProxy(const char *value) {
	ProxySetting setting;
	std::string text(value ? value : "");
	auto first = text.find_first_not_of(" \t\r\n");
	if (first == std::string::npos) {
		return setting;
	}
	text = text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
	setting.kind = ProxySetting::Kind::Invalid;
	setting.reason = std::string(kProxyEnv) + " is set but is not http://host:port (credentials go in " +
	                 kProxyAuthFileEnv + ")";
	const std::string scheme = "http://";
	if (text.compare(0, scheme.size(), scheme) != 0 || EndpointSyntaxError(text)) {
		return setting;
	}
	auto authority = text.substr(scheme.size());
	auto colon = authority.find(':');
	if (authority.find('/') != std::string::npos || colon == std::string::npos) {
		return setting;
	}
	setting.kind = ProxySetting::Kind::Through;
	setting.reason.clear();
	setting.host = authority.substr(0, colon);
	setting.port = std::stoi(authority.substr(colon + 1));
	return setting;
}

bool ParseProxyAuth(std::string content, std::string &user, std::string &password) {
	while (!content.empty() && (content.back() == '\n' || content.back() == '\r')) {
		content.pop_back();
	}
	auto colon = content.find(':');
	if (colon == 0 || colon == std::string::npos) {
		return false;
	}
	for (unsigned char c : content) {
		if (c < 0x20 || c == 0x7f) {
			return false;
		}
	}
	user = content.substr(0, colon);
	password = content.substr(colon + 1);
	return true;
}

ProxySetting ProxyFromEnv() {
	auto setting = ParseProxy(std::getenv(kProxyEnv));
	const char *file = std::getenv(kProxyAuthFileEnv);
	if (!file || !*file || setting.kind == ProxySetting::Kind::Invalid) {
		return setting;
	}
	ProxySetting invalid;
	invalid.kind = ProxySetting::Kind::Invalid;
	if (setting.kind == ProxySetting::Kind::Direct) {
		invalid.reason = std::string(kProxyAuthFileEnv) + " is set but " + kProxyEnv + " is not";
		return invalid;
	}
	// The C++ library, never DuckDB's file system, as for DUCKDB_QDRANT_CA_FILE.
	std::ifstream in(file, std::ios::binary);
	std::string content;
	if (in) {
		content.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
	}
	if (!in.good() && !in.eof()) {
		invalid.reason = std::string(kProxyAuthFileEnv) + " is set but its file cannot be read";
		return invalid;
	}
	if (content.size() > kMaxProxyAuthBytes || !ParseProxyAuth(content, setting.user, setting.password)) {
		invalid.reason = std::string(kProxyAuthFileEnv) + "'s file is not one line user:password";
		return invalid;
	}
	return setting;
}

#ifdef DUCKDB_QDRANT_TESTING
namespace {
std::mutex &FactoryMutex() {
	static std::mutex mutex;
	return mutex;
}
TransportFactory &Factory() {
	static TransportFactory factory;
	return factory;
}
} // namespace

void SetTransportFactoryForTesting(TransportFactory factory) {
	std::lock_guard<std::mutex> lock(FactoryMutex());
	Factory() = std::move(factory);
}

void AppendRequestLog(const std::string &line) {
	auto path = std::getenv("DUCKDB_QDRANT_TEST_REQUEST_LOG");
	if (!path || !*path) {
		return;
	}
#ifdef _WIN32
	// Opened per line with append-only access, which makes each WriteFile one atomic append: lines from
	// concurrent requests never interleave.
	auto handle = ::CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
	                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		return;
	}
	auto text = line + "\n";
	DWORD written = 0;
	::WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
	::CloseHandle(handle);
#else
	// Opened per line in append mode and written with one write(2), so lines from concurrent requests and
	// from several nodes sharing the path never interleave.
	auto fd = ::open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0644);
	if (fd < 0) {
		return;
	}
	auto text = line + "\n";
	ssize_t n;
	do {
		n = ::write(fd, text.data(), text.size());
	} while (n < 0 && errno == EINTR);
	::close(fd);
#endif
}
#endif

std::unique_ptr<Transport> MakeTransport(const std::string &endpoint, const std::string &api_key) {
#ifdef DUCKDB_QDRANT_TESTING
	{
		std::lock_guard<std::mutex> lock(FactoryMutex());
		if (Factory()) {
			return Factory()(endpoint, api_key);
		}
	}
#endif
	auto ca = std::getenv("DUCKDB_QDRANT_CA_FILE");
	return MakeHttpTransport(endpoint, api_key, ca ? ca : "", ProxyFromEnv());
}

} // namespace duckdb_qdrant
