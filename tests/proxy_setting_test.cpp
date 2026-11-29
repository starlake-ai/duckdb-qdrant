// QOD_QDRANT_PROXY's parser (unset or blank is direct, http://host:port is a proxy, anything else is invalid, every
// request then failing, so a typo never sends requests around the proxy) and QOD_QDRANT_PROXY_AUTH_FILE's.
#include "check.hpp"
#include "transport/transport.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <unistd.h>

using namespace qod_qdrant;
using namespace qod_qdrant_test;

namespace {
std::string Show(const char *value) {
	auto setting = ParseProxy(value);
	switch (setting.kind) {
	case ProxySetting::Kind::Direct:
		return "direct";
	case ProxySetting::Kind::Through:
		return "through " + setting.host + " " + std::to_string(setting.port);
	case ProxySetting::Kind::Invalid:
		return "invalid";
	}
	return "?";
}
std::string Auth(const std::string &content) {
	std::string user;
	std::string password;
	return ParseProxyAuth(content, user, password) ? "[" + user + "|" + password + "]" : "invalid";
}

std::string Render(const ProxySetting &setting) {
	switch (setting.kind) {
	case ProxySetting::Kind::Direct:
		return "direct";
	case ProxySetting::Kind::Through:
		return "through " + setting.host + " " + std::to_string(setting.port) +
		       (setting.user.empty() ? "" : " [" + setting.user + "|" + setting.password + "]");
	case ProxySetting::Kind::Invalid:
		return "invalid: " + setting.reason;
	}
	return "?";
}

//! ProxyFromEnv with these variables; a null leaves one unset.
std::string FromEnv(const char *proxy, const char *auth_file) {
	proxy ? setenv(kProxyEnv, proxy, 1) : unsetenv(kProxyEnv);
	auth_file ? setenv(kProxyAuthFileEnv, auth_file, 1) : unsetenv(kProxyAuthFileEnv);
	auto out = Render(ProxyFromEnv());
	unsetenv(kProxyEnv);
	unsetenv(kProxyAuthFileEnv);
	return out;
}

std::string TempFile(const std::string &content) {
	char path[] = "/tmp/qod-proxy-auth-XXXXXX";
	int fd = mkstemp(path);
	close(fd);
	std::ofstream(path, std::ios::binary) << content;
	return path;
}
} // namespace

int main() {
	Expect("unset", Show(nullptr), "direct");
	Expect("empty", Show(""), "direct");
	Expect("blank", Show("  \t "), "direct");

	Expect("host and port", Show("http://egress.internal:4750"), "through egress.internal 4750");
	Expect("IPv4", Show("http://10.0.0.5:3128"), "through 10.0.0.5 3128");
	Expect("trimmed", Show("  http://localhost:4750\n"), "through localhost 4750");
	Expect("port 65535", Show("http://p:65535"), "through p 65535");

	Expect("no port", Show("http://egress.internal"), "invalid");
	Expect("no scheme", Show("egress.internal:4750"), "invalid");
	Expect("https proxy", Show("https://egress.internal:4750"), "invalid");
	Expect("path", Show("http://egress.internal:4750/x"), "invalid");
	Expect("trailing slash", Show("http://egress.internal:4750/"), "invalid");

	// Credentials never ride in the variable (a node's environment is readable): QOD_QDRANT_PROXY_AUTH_FILE.
	Expect("userinfo", Show("http://user:pass@egress.internal:4750"), "invalid");
	Expect("user only", Show("http://user@p:3128"), "invalid");
	Expect("uppercase host", Show("http://Egress.internal:4750"), "invalid");
	Expect("IPv6", Show("http://[::1]:4750"), "invalid");
	Expect("port 0", Show("http://p:0"), "invalid");
	Expect("port 65536", Show("http://p:65536"), "invalid");
	Expect("leading zero port", Show("http://p:04750"), "invalid");
	Expect("empty port", Show("http://p:"), "invalid");
	Expect("query", Show("http://p:4750?x=1"), "invalid");
	Expect("two proxies", Show("http://a:1,http://b:2"), "invalid");

	Expect("auth", Auth("proxy-user:p@ss:w/rd"), "[proxy-user|p@ss:w/rd]");
	Expect("auth, newline", Auth("u:p\n"), "[u|p]");
	Expect("auth, crlf", Auth("u:p\r\n"), "[u|p]");
	Expect("auth, empty password", Auth("token:"), "[token|]");
	Expect("auth, spaces kept", Auth(" u : p "), "[ u | p ]");
	Expect("auth, empty", Auth(""), "invalid");
	Expect("auth, no colon", Auth("user"), "invalid");
	Expect("auth, empty user", Auth(":pass"), "invalid");
	Expect("auth, two lines", Auth("u:p\nother"), "invalid");
	Expect("auth, tab", Auth("u:p\tq"), "invalid");

	auto good = TempFile("proxy-user:p@ss:w/rd\n");
	auto bad = TempFile("no colon here\n");
	auto big = TempFile("u:" + std::string(kMaxProxyAuthBytes, 'x'));
	Expect("env, proxy only", FromEnv("http://p:3128", nullptr), "through p 3128");
	Expect("env, blank auth file", FromEnv("http://p:3128", ""), "through p 3128");
	Expect("env, credentials", FromEnv("http://p:3128", good.c_str()), "through p 3128 [proxy-user|p@ss:w/rd]");
	Expect("env, no file", FromEnv("http://p:3128", "/nonexistent/qod-proxy-auth"),
	       "invalid: QOD_QDRANT_PROXY_AUTH_FILE is set but its file cannot be read");
	Expect("env, bad file", FromEnv("http://p:3128", bad.c_str()),
	       "invalid: QOD_QDRANT_PROXY_AUTH_FILE's file is not one line user:password");
	Expect("env, big file", FromEnv("http://p:3128", big.c_str()),
	       "invalid: QOD_QDRANT_PROXY_AUTH_FILE's file is not one line user:password");
	Expect("env, auth file without proxy", FromEnv(nullptr, good.c_str()),
	       "invalid: QOD_QDRANT_PROXY_AUTH_FILE is set but QOD_QDRANT_PROXY is not");
	Expect("env, invalid proxy", FromEnv("http://u:p@p:3128", good.c_str()),
	       "invalid: QOD_QDRANT_PROXY is set but is not http://host:port (credentials go in QOD_QDRANT_PROXY_AUTH_FILE)");
	Expect("env, nothing", FromEnv(nullptr, nullptr), "direct");
	std::remove(good.c_str());
	std::remove(bad.c_str());
	std::remove(big.c_str());
	return Finish();
}
