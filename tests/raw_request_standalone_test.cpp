// qdrant_search(..., request := '<json>') on the standalone host: exactly one of query and request, the text cap,
// the profile gate, the guarded body that reaches Qdrant (filter_sql ANDed on every level, no IDF corpus, k,
// declared payload, no vectors), an ATTACH's REQUEST_FIELDS, and the point id pre-check under filter_sql.
#include "check.hpp"
#include "fake_transport.hpp"
#include "standalone_engine.hpp"

using namespace duckdb_qdrant_test;

namespace {
std::string Raw(const std::string &alias, const std::string &request, const std::string &extra = ", k => 2",
                const std::string &select = "document_id") {
	std::string doubled;
	for (auto c : request) {
		doubled += c == '\'' ? std::string("''") : std::string(1, c);
	}
	return "SELECT " + select + " FROM qdrant_search('" + alias + ".main.contracts', request => '" + doubled + "'" + extra +
	       ") ORDER BY 1";
}

std::string Hits(const std::string &points) {
	return "{\"result\":{\"points\":[" + points + "]},\"status\":\"ok\",\"time\":0.001}";
}

std::string Scrolled(const std::string &points) {
	return "{\"result\":{\"points\":[" + points + "],\"next_page_offset\":null},\"status\":\"ok\",\"time\":0.001}";
}

const std::string kHit1 = "{\"id\":1,\"version\":1,\"score\":1.0,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d1\","
                          "\"status\":\"active\",\"owner_id\":7}}";
const std::string kHit2 = "{\"id\":2,\"version\":1,\"score\":0.5,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d2\","
                          "\"status\":\"active\",\"owner_id\":8}}";

std::string Call(size_t i, bool path = false) {
	std::lock_guard<std::mutex> lock(Backend().mutex);
	if (i >= Backend().calls.size()) {
		return "no call";
	}
	return path ? Backend().calls[i].path : Backend().calls[i].body;
}

const std::string kDoc = "{\"query\":{\"text\":\"merger\",\"model\":\"qdrant/bm25\"},\"using\":\"body_bm25\",\"limit\":999,"
                         "\"with_payload\":true,\"with_vector\":true}";
// filter_sql => tenant_id = 'acme', as an argument and as the remote filter F it lowers to.
const std::string kAcme = ", filter_sql => 'tenant_id = ''acme''', k => 2";
const std::string kF = "{\"must\":[{\"key\":\"tenant_id\",\"match\":{\"value\":\"acme\"}}]}";
} // namespace

int main(int argc, char **argv) {
	std::string fixtures = std::string(argc > 1 ? argv[1] : "tests") + "/fixtures/";
	InstallFakeTransport();
	Engine e;
	auto &user = *e.con;
	auto config = ReadFile(fixtures + "sample2_canonical.json");
	Expect("attach", e.Attach("search_docs", config), "");
	Expect("attach exact_isolated",
	       e.Attach("search_exact", Patch(config, "\"guarantee\":\"filtered_retrieval\"", "\"guarantee\":\"exact_isolated\""),
	                ", READ_ONLY", "qdrant:fs-qdrant-2"),
	       "");
	Expect("attach with REQUEST_FIELDS",
	       e.Attach("search_enabled", config, ", REQUEST_FIELDS '[\"params.acorn\"]', READ_ONLY", "qdrant:fs-qdrant-3"), "");
	Contains("REQUEST_FIELDS must be valid",
	         e.Attach("search_bad", config, ", REQUEST_FIELDS '[\"Bad\"]', READ_ONLY", "qdrant:fs-qdrant-4"),
	         "REQUEST_FIELDS must be a JSON array of request path patterns");

	// Exactly one of query and request; the text cap; the profile gate. All before any request.
	Backend().Reset();
	Contains("RequestAndQueryTogetherRefused",
	         RunSql(user, Raw("search_docs", kDoc, ", query => qdrant_bm25('body_bm25', 'x'), k => 2")),
	         "search_query_unsupported: pass exactly one of query or request");
	Contains("neither query nor request keeps the query shape refusal",
	         RunSql(user, "SELECT document_id FROM qdrant_search('search_docs.main.contracts', k => 2)"),
	         "search_query_unsupported: query must be qdrant_dense, qdrant_bm25 or qdrant_rrf");
	Expect("lower the request text cap", RunSql(user, "SET GLOBAL search_max_request_text_bytes = 16"), "");
	Contains("RequestOverTextLimitRefused", RunSql(user, Raw("search_docs", kDoc)),
	         "search_query_unsupported: request: must be at most 16 bytes");
	Expect("restore the request text cap", RunSql(user, "SET GLOBAL search_max_request_text_bytes = 65536"), "");
	Contains("request not JSON", RunSql(user, Raw("search_docs", "{\"query\":")), "search_query_unsupported: request: ");
	Contains("RequestKeywordUnderExactIsolatedRefused", RunSql(user, Raw("search_exact", kDoc)),
	         "search_query_unsupported: keyword search is not enabled for this source");
	Contains("an unknown field is refused", RunSql(user, Raw("search_docs", "{\"query\":{\"text\":\"m\",\"model\":"
	                                                                        "\"qdrant/bm25\"},\"using\":\"body_bm25\","
	                                                                        "\"params\":{\"acorn\":{}}}")),
	         "search_query_unsupported: params.acorn: not supported");
	Expect("no request for any refusal", std::to_string(Backend().CallCount()), "0");

	// The guarded body: filter_sql on the keyword level, no IDF corpus (no row policy), k, declared payload only,
	// no vectors.
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("RequestSendsGuardedBody: rows", RunSql(user, Raw("search_docs", kDoc, kAcme)), "d1");
	auto body = Call(0);
	Contains("guarded body: the filter_sql filter", body, "\"filter\":" + kF);
	Contains("guarded body: no corpus without a row policy", body, "\"using\":\"body_bm25\"", "\"params\"");
	Contains("guarded body: limit k", body, "\"limit\":2,", "999");
	// tenant_id too: every row is checked against filter_sql again.
	Contains("guarded body: declared payload only, no vectors", body,
	         "\"with_payload\":{\"include\":[\"tenant_id\",\"document_id\"]},\"with_vector\":false",
	         "\"with_payload\":true");
	Contains("guarded body: the path", Call(0, true), "/points/query");
	Expect("one request", std::to_string(Backend().CallCount()), "1");

	// No filter_sql: no filter at all, and the payload paths follow the selected columns.
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Expect("rows without filter_sql", RunSql(user, Raw("search_docs", kDoc, ", k => 2", "document_id, owner_id")),
	       "d1|7,d2|8");
	Contains("no filter_sql sends no filter", Call(0), "\"with_payload\":{\"include\":[\"document_id\",\"owner_id\"]}",
	         "\"filter\"");

	// filter_sql is ANDed into the request's own filter and into every prefetch level.
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("a formula over prefetch levels",
	       RunSql(user, Raw("search_docs", "{\"prefetch\":[{\"query\":{\"text\":\"m\",\"model\":\"qdrant/bm25\"},"
	                                       "\"using\":\"body_bm25\",\"limit\":10,\"filter\":{\"must\":[{\"key\":\"status\","
	                                       "\"match\":{\"value\":\"active\"}}]}},{\"query\":{\"text\":\"n\",\"model\":"
	                                       "\"qdrant/bm25\"},\"using\":\"title_bm25\",\"limit\":10}],\"query\":{\"formula\":"
	                                       "{\"sum\":[{\"mult\":[0,\"$score\"]},\"owner_id\"]}}}",
	                        kAcme)),
	       "d1");
	body = Call(0);
	Contains("the request's filter ANDed with filter_sql", body,
	         "\"filter\":{\"must\":[" + kF + ",{\"must\":[{\"key\":\"status\",\"match\":{\"value\":\"active\"}}]}]}");
	Contains("filter_sql on the second prefetch", body,
	         "\"using\":\"title_bm25\",\"limit\":10,\"filter\":" + kF);
	Contains("filter_sql on the top level", body, "\"owner_id\"]}},\"filter\":" + kF + ",\"limit\":2,");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("order_by a declared field", RunSql(user, Raw("search_docs", "{\"query\":{\"order_by\":\"owner_id\"}}", kAcme)),
	       "d1");
	Contains("order_by sent with filter_sql", Call(0), "{\"query\":{\"order_by\":\"owner_id\"},\"filter\":" + kF);

	// An enabled field is copied; the same field on a source that did not enable it is refused (above).
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("enabled field accepted",
	       RunSql(user, Raw("search_enabled", "{\"query\":{\"text\":\"m\",\"model\":\"qdrant/bm25\"},\"using\":"
	                                          "\"body_bm25\",\"params\":{\"acorn\":{\"enable\":true}}}")),
	       "d1");
	Contains("enabled field sent verbatim", Call(0), "\"params\":{\"acorn\":{\"enable\":true}}");

	// Point ids: checked under filter_sql first; an id filter_sql hides and a missing one answer alike.
	Backend().Reset();
	Backend().handler = [](const FakeCall &c) {
		return c.path.find("/points/scroll") != std::string::npos ? Reply(200, Scrolled("")) : Reply(200, Hits(kHit1));
	};
	auto hidden = RunSql(user, Raw("search_docs", "{\"query\":57,\"using\":\"body_bm25\"}", kAcme));
	auto missing = RunSql(user, Raw("search_docs", "{\"query\":999,\"using\":\"body_bm25\"}", kAcme));
	Contains("HiddenAndMissingIdAnswerAlike: hidden", hidden, "search_query_unsupported: query: point not found");
	Expect("HiddenAndMissingIdAnswerAlike: same text", missing, hidden);
	Expect("only the pre-checks ran", std::to_string(Backend().CallCount()), "2");
	Contains("the pre-check is a scroll", Call(0, true), "/points/scroll");
	Expect("the pre-check carries filter_sql and the ids", Call(0),
	       "{\"filter\":{\"must\":[" + kF + ",{\"has_id\":[57]}]},\"limit\":1,\"with_payload\":false,\"with_vector\":false}");
	Backend().Reset();
	Backend().handler = [](const FakeCall &c) {
		return c.path.find("/points/scroll") != std::string::npos ? Reply(200, Scrolled("{\"id\":57,\"version\":1}"))
		                                                          : Reply(200, Hits(kHit1));
	};
	Expect("a visible id searches", RunSql(user, Raw("search_docs", "{\"query\":57,\"using\":\"body_bm25\"}")), "d1");
	Expect("pre-check then search", std::to_string(Backend().CallCount()), "2");
	Expect("without filter_sql the pre-check holds only the ids", Call(0),
	       "{\"filter\":{\"must\":[{\"has_id\":[57]}]},\"limit\":1,\"with_payload\":false,\"with_vector\":false}");
	Contains("then the search", Call(1, true), "/points/query");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	RunSql(user, Raw("search_docs", kDoc));
	Expect("PrecheckSkippedWithoutIds", std::to_string(Backend().CallCount()), "1");

	// A hit outside filter_sql is the source's fault, never a row.
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(Patch(kHit1, "\"acme\"", "\"other\"")))};
	Contains("a hit outside filter_sql", RunSql(user, Raw("search_docs", kDoc, kAcme)), "search_schema_mismatch");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Contains("more hits than k", RunSql(user, Raw("search_docs", kDoc, ", k => 1")), "search_schema_mismatch");

	// Transport failures: a failed pre-check stops before the search; a refused search is an error, not rows.
	Backend().Reset();
	Backend().replies = {Broken(duckdb_qdrant::Failure::Other)};
	Contains("a failed pre-check", RunSql(user, Raw("search_docs", "{\"query\":57,\"using\":\"body_bm25\"}")),
	         "search_source_unavailable");
	Expect("no search after a failed pre-check", std::to_string(Backend().CallCount()), "1");
	Backend().Reset();
	Backend().replies = {Reply(400, "{\"status\":{\"error\":\"bad request\"}}")};
	Contains("a refused search", RunSql(user, Raw("search_docs", kDoc)), "search_source_unavailable");
	Expect("a 400 is not retried", std::to_string(Backend().CallCount()), "1");
	return Finish();
}
