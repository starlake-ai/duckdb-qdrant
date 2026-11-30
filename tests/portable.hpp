// What the tests need from POSIX, on Windows too: setenv/unsetenv, a fresh temporary file, \n line ends on stdout,
// and the fd calls (open, dup, dup2, close) that capture stderr. MSVC's CRT has the fd calls under their POSIX names in <io.h>;
// the rest is defined here on top of it.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <filesystem>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#include <vector>

// _putenv_s with an empty value removes the variable, as unsetenv does.
inline int setenv(const char *name, const char *value, int) {
	return _putenv_s(name, value);
}
inline int unsetenv(const char *name) {
	return _putenv_s(name, "");
}
#else
#include <unistd.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif
#endif

namespace duckdb_qdrant_test {

//! Windows: stdout in binary mode, so a line ends in \n as on POSIX rather than \r\n.
inline void BinaryStdout() {
#ifdef _WIN32
	_setmode(_fileno(stdout), _O_BINARY);
#endif
}

//! Creates an empty file named `stem` plus a unique suffix in the temporary directory and returns its path.
inline std::string MakeTempFile(const std::string &stem) {
#ifdef _WIN32
	auto pattern = (std::filesystem::temp_directory_path() / (stem + "XXXXXX")).string();
	std::vector<char> path(pattern.begin(), pattern.end());
	path.push_back('\0');
	int fd = -1;
	if (_mktemp_s(path.data(), path.size()) != 0 ||
	    _sopen_s(&fd, path.data(), _O_CREAT | _O_EXCL | _O_RDWR | _O_BINARY, _SH_DENYNO, _S_IREAD | _S_IWRITE) != 0) {
		throw std::runtime_error("cannot create a temporary file from " + pattern);
	}
	_close(fd);
	return path.data();
#else
	auto pattern = "/tmp/" + stem + "XXXXXX";
	std::string path = pattern;
	int fd = mkstemp(&path[0]);
	if (fd < 0) {
		throw std::runtime_error("cannot create a temporary file from " + pattern);
	}
	close(fd);
	return path;
#endif
}

} // namespace duckdb_qdrant_test
