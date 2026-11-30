// qdrant_search on the standalone host: bind without I/O, exact lowering of filter_sql alone before the remote
// top-k, k and default k, vector validation, virtual columns, local recheck of every hit, outer WHERE applied
// after k, prepared statements and rebinds, refusals and transport failures, and the seal checked at init.
#include "catalog/catalog.hpp"
#include "check.hpp"
#include "duckdb/catalog/catalog.hpp"
#include "duckdb/function/table_function.hpp"
#include "fake_transport.hpp"
#include "lower/scan_data.hpp"
#include "lower/search.hpp"
#include "standalone_engine.hpp"

using namespace duckdb_qdrant_test;

namespace {
std::string Vector(size_t n, const std::string &value = "0.5") {
	std::string out = "[";
	for (size_t i = 0; i < n; ++i) {
		out += (i ? "," : "") + value;
	}
	return out + "]::FLOAT[]";
}

std::string Search(const std::string &args, const std::string &select = "document_id, _qdrant_score",
                   const std::string &tail = "ORDER BY _qdrant_score DESC") {
	return "SELECT " + select + " FROM qdrant_search('search_docs.main.contracts', " + args + ") " + tail;
}

//! A hand-spelled query value of the current shape: kind, vector name and vector given, the other fields NULL.
std::string Spelled(const std::string &kind, const std::string &name, const std::string &vector) {
	return "{'kind': " + kind + ", 'vector_name': " + name + ", 'vector': " + vector +
	       ", 'text': NULL, 'prefetch_k': NULL, 'branches': NULL}";
}

std::string Hits(const std::string &points) {
	return "{\"result\":{\"points\":[" + points + "]},\"status\":\"ok\",\"time\":0.001}";
}

const std::string kHit1 = "{\"id\":1,\"version\":1,\"score\":1.0,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d1\","
                          "\"status\":\"active\",\"owner_id\":7}}";
const std::string kHit2 = "{\"id\":2,\"version\":1,\"score\":0.5,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d2\","
                          "\"status\":\"active\",\"owner_id\":8}}";

std::string Body(size_t i) {
	std::lock_guard<std::mutex> lock(Backend().mutex);
	return i < Backend().calls.size() ? Backend().calls[i].body : "no call";
}
} // namespace

int main(int argc, char **argv) {
	std::string fixtures = std::string(argc > 1 ? argv[1] : "tests") + "/fixtures/";
	InstallFakeTransport();
	Engine e;
	auto &user = *e.con;
	auto config = ReadFile(fixtures + "sample_canonical.json");
	Expect("attach", e.Attach("search_docs", config), "");

	auto dense = "query => qdrant_dense('text_dense', " + Vector(768) + ")";
	{
		// Bind, post_bind and pre_optimize do no remote I/O: a prepared or explained search sends nothing.
		Backend().Reset();
		auto prepared = user.Prepare(Search(dense + ", k => 2"));
		ExpectTrue("prepare a search", !prepared->HasError());
		Contains("explain a search", RunSql(user, "EXPLAIN " + Search(dense + ", k => 2")), "QDRANT_SEARCH");
		Expect("no request before execution", std::to_string(Backend().CallCount()), "0");
	}
	Expect("qdrant_dense type", RunSql(user, "SELECT typeof(qdrant_dense('v', [1.5]::FLOAT[]))"),
	       "STRUCT(kind VARCHAR, vector_name VARCHAR, vector FLOAT[], \"text\" VARCHAR, prefetch_k BIGINT, "
	       "branches STRUCT(kind VARCHAR, vector_name VARCHAR, vector FLOAT[], \"text\" VARCHAR)[])");
	Expect("qdrant_dense value", RunSql(user, "SELECT qdrant_dense('v', [1.5]::FLOAT[])"),
	       "{'kind': dense, 'vector_name': v, 'vector': [1.5], 'text': NULL, 'prefetch_k': NULL, 'branches': NULL}");
	Contains("qdrant_dense needs a constant vector name",
	         RunSql(user, "SELECT qdrant_dense(s, [1.5]::FLOAT[]) FROM (VALUES ('v')) t(s)"), "search_query_unsupported: ");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Expect("search rows", RunSql(user, Search(dense + ", filter_sql => 'status = ''active''', k => 2")), "d1|1.0,d2|0.5");
	Contains("U lowered alone, k as the limit, projected and filter fields only", Body(0),
	         "\"using\":\"text_dense\",\"filter\":{\"must\":[{\"key\":\"status\",\"match\":{\"value\":\"active\"}}]},"
	         "\"limit\":2,\"with_payload\":{\"include\":[\"document_id\",\"status\"]},\"with_vector\":false}");
	Contains("vector serialized", Body(0), "{\"query\":[0.5,0.5,");

	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("default k", RunSql(user, Search(dense, "document_id", "")), "d1");
	Contains("default k is search_default_k", Body(0), "\"limit\":10,");
	Contains("no filter_sql: no filter at all", Body(0), "\"using\":\"text_dense\",\"limit\":10,", "\"filter\"");
	// A search_max_k below search_default_k caps the default too: the call that gives no k still runs.
	Expect("raise the default k", RunSql(user, "SET GLOBAL search_default_k = 50"), "");
	Expect("lower the max k", RunSql(user, "SET GLOBAL search_max_k = 20"), "");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("default k above max k", RunSql(user, Search(dense, "document_id", "")), "d1");
	Contains("default k capped by search_max_k", Body(0), "\"limit\":20,");
	Contains("an explicit k above search_max_k still refuses", RunSql(user, Search(dense + ", k => 21")),
	         "search_query_unsupported: k must be in 1..20");
	Expect("reset the default k", RunSql(user, "RESET search_default_k"), "");
	Expect("reset the max k", RunSql(user, "RESET search_max_k"), "");

	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Expect("outer WHERE filters after k", RunSql(user, Search(dense + ", k => 2", "document_id", "WHERE owner_id = 8")), "d2");
	Contains("outer WHERE never pushed below k", Body(0), "\"limit\":2,", "owner_id\",\"match");

	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Expect("virtual columns: _qdrant_id and the point's score",
	       RunSql(user, Search(dense + ", k => 2", "_qdrant_id, document_id, _qdrant_score", "ORDER BY 1")), "1|d1|1.0,2|d2|0.5");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("parameter names match as DuckDB matches them",
	       RunSql(user, Search(dense + ", FILTER_SQL => 'status = ''active''', K => 3", "document_id", "")), "d1");
	Contains("an upper-case filter_sql is still lowered", Body(0),
	         "{\"key\":\"status\",\"match\":{\"value\":\"active\"}}]},\"limit\":3,");
	auto literal = Spelled("'dense'", "'text_dense'", Vector(768));
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("a hand-built query struct goes through the same checks", RunSql(user, Search("query => " + literal, "document_id", "")),
	       "d1");
	Contains("and builds the same request", Body(0), "\"using\":\"text_dense\"");
	Backend().Reset();
	Contains("a hand-spelled struct of the old three-field shape no longer binds",
	         RunSql(user, Search("query => {'kind': 'dense', 'vector_name': 'text_dense', 'vector': " + Vector(768) + "}")),
	         "Binder Error: No function matches");
	Expect("and sends nothing", std::to_string(Backend().CallCount()), "0");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits("{\"id\":3,\"score\":0.7,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d3\","
	                                     "\"status\":\"draft\"}}"))};
	Contains("a hit outside U fails the statement",
	         RunSql(user, Search(dense + ", filter_sql => 'status = ''active''', k => 2", "document_id", "")),
	         "search_schema_mismatch: ", "draft");
	Backend().Reset();
	{
		// Over the parse budget (kResponseJsonLimits.max_nodes): search_budget_exceeded, detail only logged.
		std::string many = "{\"result\":{\"points\":[0";
		for (int i = 0; i < 1048576; ++i) {
			many += ",0";
		}
		many += "]},\"status\":\"ok\"}";
		Backend().replies = {Reply(200, many)};
	}
	auto over = RunSql(user, Search(dense + ", k => 2"));
	Contains("query response over the parse budget", over, "search_budget_exceeded: ", "search_schema_mismatch");
	Contains("tenant text of the budget refusal", over, "Invalid Input Error: search_budget_exceeded: the search response", "{");

	// Column mapping: two VARCHAR fields in filter_sql lower onto their own payload keys; the include list is
	// projected plus filter fields, in declared order.
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("two-field filter_sql search",
	       RunSql(user, Search(dense + ", filter_sql => 'document_id = ''d1'' AND status = ''active''', k => 2",
	                           "owner_id, _qdrant_score", "")),
	       "7|1.0");
	Contains("each field on its own key, include in declared order", Body(0),
	         "\"filter\":{\"must\":[{\"key\":\"document_id\",\"match\":{\"value\":\"d1\"}},{\"key\":\"status\","
	         "\"match\":{\"value\":\"active\"}}]},\"limit\":2,"
	         "\"with_payload\":{\"include\":[\"document_id\",\"status\",\"owner_id\"]},\"with_vector\":false}");

	// filter_sql over search_max_filter_nodes: refused at bind, in the connector's words.
	Expect("lower the node budget", RunSql(user, "SET GLOBAL search_max_filter_nodes = 1"), "");
	Backend().Reset();
	auto two_nodes = dense + ", filter_sql => 'status = ''active'' AND document_id = ''d1''', k => 2";
	Contains("filter_sql over the node budget", RunSql(user, Search(two_nodes)),
	         "search_budget_exceeded: filter_sql has more filter nodes than search_max_filter_nodes", "row policy");
	Contains("refused at bind: a prepare fails too", user.Prepare(Search(two_nodes))->GetError(),
	         "search_budget_exceeded: filter_sql has more filter nodes");
	Expect("no request for filter_sql over the node budget", std::to_string(Backend().CallCount()), "0");
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("one node fits the node budget",
	       RunSql(user, Search(dense + ", filter_sql => 'status = ''active''', k => 2", "document_id", "")), "d1");
	Expect("reset the node budget", RunSql(user, "RESET search_max_filter_nodes"), "");

	// An IN list lowers to match any; its field is decoded for the recheck, and a hit outside it fails.
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Expect("IN filter_sql search",
	       RunSql(user, Search(dense + ", filter_sql => 'owner_id IN (7, 8)', k => 2", "document_id", "ORDER BY 1")), "d1,d2");
	Contains("IN lowered", Body(0), "\"filter\":{\"must\":[{\"key\":\"owner_id\",\"match\":{\"any\":[7,8]}}]},");
	Contains("filter fields decoded for the recheck", Body(0), "\"include\":[\"document_id\",\"owner_id\"]");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits("{\"id\":3,\"score\":0.7,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d3\","
	                                     "\"owner_id\":9}}"))};
	Contains("a hit outside the IN list fails the statement",
	         RunSql(user, Search(dense + ", filter_sql => 'owner_id IN (7, 8)', k => 2", "document_id", "")),
	         "search_schema_mismatch: ", "d3");

	Backend().Reset();
	for (auto bad : {dense + ", k => 0", dense + ", k => 1001", "query => qdrant_dense('text_dense', " + Vector(3) + ")",
	                 "query => qdrant_dense('no_such_vector', " + Vector(768) + ")", std::string("k => 2"),
	                 dense + ", filter_sql => 'status LIKE ''a%'''", dense + ", filter_sql => 'secret_col = 1'",
	                 "query => qdrant_dense('text_dense', " + Vector(768, "NULL") + ")"}) {
		Contains("refused at bind: " + bad.substr(0, 60), RunSql(user, Search(bad)), "search_query_unsupported: ");
	}
	Contains("not a qdrant relation", RunSql(user, "SELECT * FROM qdrant_search('memory.main.nope', " + dense + ")"),
	         "search_query_unsupported: ");
	Expect("a plain table", RunSql(user, "CREATE TABLE plain (x INTEGER)"), "");
	Contains("a table of another catalog", RunSql(user, "SELECT * FROM qdrant_search('memory.main.plain', " + dense + ")"),
	         "search_query_unsupported: ");
	Contains("a NULL relation", RunSql(user, "SELECT * FROM qdrant_search(NULL, " + dense + ")"), "search_query_unsupported: ");
	for (auto bad : {"query => qdrant_dense('text_dense', " + Vector(767) + " || ['nan'::FLOAT])",
	                 "query => qdrant_dense('text_dense', " + Vector(767) + " || ['inf'::FLOAT])",
	                 "query => qdrant_dense('text_dense', " + Vector(767) + " || ['-inf'::FLOAT])",
	                 "query => qdrant_dense(NULL, " + Vector(768) + ")", std::string("query => NULL"),
	                 "query => " + Spelled("'sparse'", "'text_dense'", Vector(768)),
	                 "query => " + Spelled("NULL", "'text_dense'", Vector(768)),
	                 "query => " + Spelled("'dense'", "'no_such_vector'", Vector(768)),
	                 dense + ", filter_sql => 'status = ?'", dense + ", filter_sql => 'status = $1'"}) {
		auto refusal = RunSql(user, Search(bad));
		Contains("refused at bind: " + bad.substr(0, 60), refusal, "search_query_unsupported: ");
		Contains("refusal names no collection: " + bad.substr(0, 40), refusal, "search_query_unsupported: ", "contracts_v3");
		Contains("refusal names no backend: " + bad.substr(0, 40), refusal, "search_query_unsupported: ", "qdrant.internal");
	}
	for (auto bad : {std::string("query => qdrant_dense('text_dense', NULL::FLOAT[])"),
	                 std::string("query => qdrant_dense('text_dense', []::FLOAT[])"),
	                 "query => " + Spelled("'dense'", "'text_dense'", "NULL::FLOAT[]"), dense + ", k => NULL",
	                 dense + ", k => NULL::BIGINT", dense + ", filter_sql => NULL"}) {
		Contains("explicit NULL or empty refused: " + bad.substr(0, 60), RunSql(user, Search(bad)), "search_query_unsupported: ");
	}
	Contains("a name with an unbalanced quote", RunSql(user, "SELECT * FROM qdrant_search('\"search_docs', " + dense + ")"),
	         "search_query_unsupported: ");
	Expect("no request for any refusal", std::to_string(Backend().CallCount()), "0");
	Expect("prepare with k as a parameter", RunSql(user, "PREPARE kp AS " + Search(dense + ", k := ?", "document_id", "")), "");
	Contains("k bound to NULL at execution", RunSql(user, "EXECUTE kp(NULL)"), "search_query_unsupported: ");
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("k bound at execution", RunSql(user, "EXECUTE kp(1)"), "d1");
	Contains("the bound k is the limit", Body(0), "\"limit\":1,");
	Backend().Reset();

	Expect("prepare with the vector as a parameter (:= as the contract writes it)",
	       RunSql(user, "PREPARE v AS SELECT document_id FROM qdrant_search('search_docs.main.contracts', "
	                    "query := qdrant_dense('text_dense', ?::FLOAT[]), k := 1)"),
	       "");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("execute binds the vector", RunSql(user, "EXECUTE v(" + Vector(768) + ")"), "d1");
	Contains("the bound vector reached the request", Body(0), "{\"query\":[0.5,0.5,");
	Backend().Reset();
	Contains("a vector of the wrong size is refused at execution", RunSql(user, "EXECUTE v(" + Vector(3) + ")"),
	         "search_query_unsupported: ");
	Expect("and sends nothing", std::to_string(Backend().CallCount()), "0");

	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Contains("more hits than k", RunSql(user, Search(dense + ", k => 1")), "search_schema_mismatch: ");
	Backend().Reset();
	Backend().replies = {Broken(duckdb_qdrant::Failure::Cancelled)};
	Contains("cancellation interrupts", RunSql(user, Search(dense + ", k => 2")), "Interrupted");

	// A prepared search without parameters runs again, with the same request, at each execution.
	Expect("prepare without parameters", RunSql(user, "PREPARE w AS " + Search(dense + ", k => 2", "document_id", "")), "");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("execute without parameters", RunSql(user, "EXECUTE w"), "d1");
	Contains("no filter without filter_sql", Body(0), "\"using\":\"text_dense\",\"limit\":2,", "\"filter\"");

	Expect("prepare", RunSql(user, "PREPARE s AS " + Search(dense + ", filter_sql => ?, k => 2", "document_id", "ORDER BY 1")), "");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("execute", RunSql(user, "EXECUTE s('status = ''active''')"), "d1");
	Contains("the bound filter_sql is lowered", Body(0), "{\"key\":\"status\",\"match\":{\"value\":\"active\"}}");
	Contains("filter revalidated each execution", RunSql(user, "EXECUTE s('status LIKE ''a%''')"), "search_query_unsupported: ");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("another filter at the next execution", RunSql(user, "EXECUTE s('owner_id = 7')"), "d1");
	Contains("the new filter lowered", Body(0), "{\"key\":\"owner_id\",\"match\":{\"value\":7}}", "\"status\",\"match");

	// A prepared statement whose catalog is detached, and maybe attached again, is rebound (the search
	// records its catalog read as a base table reference does) instead of reading the freed table entry.
	Expect("prepare a search before DETACH", RunSql(user, "PREPARE d AS " + Search(dense + ", k => 2", "document_id", "")), "");
	Expect("prepare a plain scan before DETACH", RunSql(user, "PREPARE p AS SELECT document_id FROM search_docs.main.contracts"),
	       "");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("execute before DETACH", RunSql(user, "EXECUTE d"), "d1");
	Expect("detach", RunSql(user, "DETACH search_docs"), "");
	Expect("attach again", e.Attach("search_docs", config), "");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("execute after DETACH and ATTACH rebinds", RunSql(user, "EXECUTE d"), "d1");
	Expect("one request after the rebind", std::to_string(Backend().CallCount()), "1");
	Backend().Reset();
	Backend().replies = {Reply(200, "{\"result\":{\"points\":[" + kHit1 + "],\"next_page_offset\":null},\"status\":\"ok\"}")};
	Expect("a prepared plain scan rebinds too", RunSql(user, "EXECUTE p"), "d1");
	Expect("detach again", RunSql(user, "DETACH search_docs"), "");
	Backend().Reset();
	Contains("execute after DETACH refuses", RunSql(user, "EXECUTE d"), "search_query_unsupported: ");
	Expect("and sends nothing", std::to_string(Backend().CallCount()), "0");
	Expect("attach for the rest", e.Attach("search_docs", config), "");

	{
		// The datatype branch of CheckedVector: the config parser admits only float32, so a registry entry
		// with another datatype is built directly.
		duckdb_qdrant::VectorSpec spec;
		spec.name = "v";
		spec.dimensions = 2;
		spec.datatype = "float32";
		auto two = duckdb::Value::LIST(duckdb::LogicalType::FLOAT, {duckdb::Value::FLOAT(1), duckdb::Value::FLOAT(2)});
		Expect("float32 vector accepted", ErrorOf([&] { duckdb_qdrant::CheckedVector(two, spec); }), "no error");
		spec.datatype = "float16";
		Contains("another datatype refused", ErrorOf([&] { duckdb_qdrant::CheckedVector(two, spec); }), "search_query_unsupported: ");
	}
	{
		// The search's global init checks the column ids once, then the seal, before any I/O; a bind data
		// that is not ours fails closed with a coded error. Bind seals standalone, so a bind data built
		// without it is unsealed.
		user.BeginTransaction();
		auto &context = *user.context;
		auto entry = duckdb::Catalog::GetEntry<duckdb::TableCatalogEntry>(
		    context, duckdb::QualifiedName(duckdb::Identifier("search_docs"), duckdb::Identifier("main"),
		                                   duckdb::Identifier("contracts")),
		    duckdb::OnEntryNotFound::RETURN_NULL);
		auto table = entry ? dynamic_cast<duckdb_qdrant::QdrantTableEntry *>(entry.get()) : nullptr;
		ExpectTrue("the table entry is a qdrant table", table != nullptr);
		if (table) {
			duckdb_qdrant::QdrantScanData bind(*table, true);
			ExpectTrue("search bind data is bounded", bind.IsBounded());
			auto function = duckdb_qdrant::SearchFunction();
			duckdb::vector<duckdb::idx_t> no_projection;
			Backend().Reset();
			duckdb::TableFunctionInitInput bad(&bind, duckdb::vector<duckdb::column_t> {1, 6}, no_projection, nullptr);
			Contains("unknown column id refused at init", ErrorOf([&] { function.init_global(context, bad); }),
			         "search_query_unsupported: ");
			duckdb::TableFunctionInitInput good(&bind, duckdb::vector<duckdb::column_t> {1, duckdb_qdrant::ScoreColumn()},
			                                    no_projection, nullptr);
			Contains("known column ids reach the seal check", ErrorOf([&] { function.init_global(context, good); }),
			         "qdrant: this scan was not sealed");
			duckdb::TableFunctionData foreign_data;
			duckdb::TableFunctionInitInput foreign_input(&foreign_data, duckdb::vector<duckdb::column_t> {1}, no_projection,
			                                             nullptr);
			Contains("foreign bind data refused at init", ErrorOf([&] { function.init_global(context, foreign_input); }),
			         "search_query_unsupported: ");
			Expect("no request from any init refusal", std::to_string(Backend().CallCount()), "0");
		}
		user.Rollback();
	}
	return Finish();
}
