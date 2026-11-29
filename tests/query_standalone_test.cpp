// The query constructors on the standalone host: qdrant_dense, qdrant_bm25 and qdrant_rrf build one query type, unused
// fields NULL; prefetch_k is keyword-only with a NULL default; vector names are constants; nothing is sent.
#include "check.hpp"
#include "fake_transport.hpp"
#include "standalone_engine.hpp"
#include "lower/query.hpp"

using namespace duckdb_qdrant_test;

namespace {
const std::string kType = "STRUCT(kind VARCHAR, vector_name VARCHAR, vector FLOAT[], \"text\" VARCHAR, prefetch_k BIGINT, "
                          "branches STRUCT(kind VARCHAR, vector_name VARCHAR, vector FLOAT[], \"text\" VARCHAR)[])";
const std::string kTwo = "[qdrant_bm25('b', 'x'), qdrant_dense('v', [1.5]::FLOAT[])]";
const std::string kTwoBranches = "[{'kind': bm25, 'vector_name': b, 'vector': NULL, 'text': x}, "
                                 "{'kind': dense, 'vector_name': v, 'vector': [1.5], 'text': NULL}]";

std::string Rrf(const std::string &prefetch_k, const std::string &branches = kTwoBranches) {
	return "{'kind': rrf, 'vector_name': NULL, 'vector': NULL, 'text': NULL, 'prefetch_k': " + prefetch_k +
	       ", 'branches': " + branches + "}";
}
} // namespace

int main() {
	InstallFakeTransport();
	Engine e;
	Backend().Reset();
	auto &user = *e.con;

	Expect("QueryType()", duckdb_qdrant::QueryType().ToString(), kType);
	Expect("qdrant_dense type", RunSql(user, "SELECT typeof(qdrant_dense('v', [1.5]::FLOAT[]))"), kType);
	Expect("qdrant_bm25 type", RunSql(user, "SELECT typeof(qdrant_bm25('body_bm25', 'merger'))"), kType);
	Expect("qdrant_rrf type", RunSql(user, "SELECT typeof(qdrant_rrf(" + kTwo + "))"), kType);
	Expect("qdrant_bm25 value", RunSql(user, "SELECT qdrant_bm25('body_bm25', 'merger agreement')"),
	       "{'kind': bm25, 'vector_name': body_bm25, 'vector': NULL, 'text': merger agreement, 'prefetch_k': NULL, "
	       "'branches': NULL}");
	Expect("qdrant_bm25 keeps the text as given (qdrant_search trims)", RunSql(user, "SELECT qdrant_bm25('b', '  x ').text"), "  x ");
	Expect("qdrant_rrf value, prefetch_k omitted", RunSql(user, "SELECT qdrant_rrf(" + kTwo + ")"), Rrf("NULL"));
	Expect("prefetch_k :=", RunSql(user, "SELECT qdrant_rrf(" + kTwo + ", prefetch_k := 50)"), Rrf("50"));
	Expect("prefetch_k =>", RunSql(user, "SELECT qdrant_rrf(" + kTwo + ", prefetch_k => 50)"), Rrf("50"));
	Expect("PREFETCH_K, as DuckDB matches names", RunSql(user, "SELECT qdrant_rrf(" + kTwo + ", PREFETCH_K := 50)"), Rrf("50"));
	Expect("prefetch_k := NULL", RunSql(user, "SELECT qdrant_rrf(" + kTwo + ", prefetch_k := NULL)"), Rrf("NULL"));
	Contains("prefetch_k is keyword-only", RunSql(user, "SELECT qdrant_rrf(" + kTwo + ", 50)"), "Binder Error: No function matches");
	Contains("no other keyword", RunSql(user, "SELECT qdrant_rrf(" + kTwo + ", k := 50)"), "Binder Error: No function matches");
	Expect("a nested qdrant_rrf keeps its kind as a branch",
	       RunSql(user, "SELECT qdrant_rrf([qdrant_rrf(" + kTwo + "), qdrant_dense('v', [1.5]::FLOAT[])]).branches"),
	       "[{'kind': rrf, 'vector_name': NULL, 'vector': NULL, 'text': NULL}, "
	       "{'kind': dense, 'vector_name': v, 'vector': [1.5], 'text': NULL}]");
	Expect("a NULL element is a NULL branch", RunSql(user, "SELECT qdrant_rrf([NULL, qdrant_bm25('b', 'x')]).branches"),
	       "[NULL, {'kind': bm25, 'vector_name': b, 'vector': NULL, 'text': x}]");
	Expect("no branches", RunSql(user, "SELECT qdrant_rrf([]).branches"), "[]");
	Expect("NULL branches list", RunSql(user, "SELECT qdrant_rrf(NULL)"), "NULL");
	Expect("NULL text", RunSql(user, "SELECT qdrant_bm25('b', NULL)"), "NULL");
	Expect("NULL vector name", RunSql(user, "SELECT qdrant_bm25(NULL, 'x')"), "NULL");
	Contains("qdrant_bm25 needs a constant vector name", RunSql(user, "SELECT qdrant_bm25(s, 'x') FROM (VALUES ('b')) t(s)"),
	         "search_query_unsupported: qdrant_bm25 needs a constant vector name");
	Contains("qdrant_dense needs a constant vector name",
	         RunSql(user, "SELECT qdrant_dense(s, [1.5]::FLOAT[]) FROM (VALUES ('v')) t(s)"),
	         "search_query_unsupported: qdrant_dense needs a constant vector name");
	Expect("prepare the text as a parameter", RunSql(user, "PREPARE t AS SELECT qdrant_bm25('body_bm25', ?).text"), "");
	Expect("execute binds the text", RunSql(user, "EXECUTE t('merger')"), "merger");
	Expect("prepare prefetch_k as a parameter",
	       RunSql(user, "PREPARE p AS SELECT qdrant_rrf(" + kTwo + ", prefetch_k := ?).prefetch_k"), "");
	Expect("execute binds prefetch_k", RunSql(user, "EXECUTE p(7)"), "7");
	Expect("building query values sends nothing", std::to_string(Backend().CallCount()), "0");

	return Finish();
}
