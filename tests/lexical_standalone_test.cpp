// Keyword (qdrant_bm25) and hybrid (qdrant_rrf) qdrant_search on the standalone host and the fake transport: the
// guarantee gate and every query refusal at bind with zero requests, the request shapes with filter_sql as F on
// every stage and no IDF corpus at all (no row policy), sparse vector options in query.options, the settings,
// prepared statements, the local recheck of every hit, and transport failures.
#include "check.hpp"
#include "fake_transport.hpp"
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

const std::string kDense = "qdrant_dense('text_dense', " + Vector(768) + ")";
const std::string kKeyword = "qdrant_bm25('body_bm25', 'merger agreement')";
const std::string kHybrid = "qdrant_rrf([" + kKeyword + ", " + kDense + "])";

std::string Search(const std::string &args, const std::string &select = "document_id, _qdrant_score",
                   const std::string &tail = "ORDER BY _qdrant_score DESC", const std::string &relation = "search_docs") {
	return "SELECT " + select + " FROM qdrant_search('" + relation + ".main.contracts', " + args + ") " + tail;
}

std::string Hits(const std::string &points) {
	return "{\"result\":{\"points\":[" + points + "]},\"status\":\"ok\",\"time\":0.001}";
}

const std::string kHit1 = "{\"id\":1,\"version\":1,\"score\":7.1,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d1\","
                          "\"status\":\"active\",\"owner_id\":7}}";
const std::string kHit2 = "{\"id\":2,\"version\":1,\"score\":5.6,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d2\","
                          "\"status\":\"active\",\"owner_id\":8}}";

std::string Body(size_t i) {
	std::lock_guard<std::mutex> lock(Backend().mutex);
	return i < Backend().calls.size() ? Backend().calls[i].body : "no call";
}

std::string Calls() {
	return std::to_string(Backend().CallCount());
}

const std::string kU = "{\"key\":\"status\",\"match\":{\"value\":\"active\"}}";
} // namespace

int main(int argc, char **argv) {
	std::string fixtures = std::string(argc > 1 ? argv[1] : "tests") + "/fixtures/";
	InstallFakeTransport();
	Engine e;
	auto &user = *e.con;
	auto lexical = ReadFile(fixtures + "sample2_canonical.json");
	Expect("attach a filtered_retrieval source", e.Attach("search_docs", lexical), "");
	// The same collection staged under exact_isolated: sparse vectors declared, keyword search refused.
	auto staged = Patch(lexical, "\"guarantee\":\"filtered_retrieval\"", "\"guarantee\":\"exact_isolated\"");
	Expect("attach an exact_isolated source", e.Attach("staged_docs", staged, ", READ_ONLY", "qdrant:fs-qdrant-2"), "");
	// body_bm25 declares tokenizer options, title_bm25 none.
	auto tuned = Patch(lexical, "\"name\":\"body_bm25\",\"options\":{}",
	                   "\"name\":\"body_bm25\",\"options\":{\"language\":\"english\",\"lowercase\":true,\"stopwords\":[\"the\"]}");
	Expect("attach a source with sparse vector options", e.Attach("tuned_docs", tuned, ", READ_ONLY", "qdrant:fs-qdrant-3"), "");

	{
		Backend().Reset();
		ExpectTrue("prepare a keyword search", !user.Prepare(Search("query => " + kKeyword + ", k => 2"))->HasError());
		ExpectTrue("prepare a hybrid search", !user.Prepare(Search("query => " + kHybrid + ", k => 2"))->HasError());
		Contains("explain a hybrid search", RunSql(user, "EXPLAIN " + Search("query => " + kHybrid + ", k => 2")), "QDRANT_SEARCH");
		Expect("no request before execution", Calls(), "0");
	}

	// Keyword: F = U from filter_sql, no corpus so the request carries no params at all (statistics over the
	// whole collection), the text trimmed, k as the limit.
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Expect("keyword rows", RunSql(user, Search("query => qdrant_bm25('body_bm25', '  merger agreement \n'), "
	                                           "filter_sql => 'status = ''active''', k => 2")),
	       "d1|7.1,d2|5.6");
	Expect("keyword request", Body(0),
	       "{\"query\":{\"text\":\"merger agreement\",\"model\":\"qdrant/bm25\"},\"using\":\"body_bm25\",\"filter\":{\"must\":[" +
	           kU + "]},\"limit\":2,\"with_payload\":{\"include\":[\"document_id\",\"status\"]},\"with_vector\":false}");
	Expect("one request", Calls(), "1");

	// Hybrid: one prefetch per branch with F, the keyword one without params, prefetch_k defaulting to
	// max(k, 100).
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Expect("hybrid rows", RunSql(user, Search("query => " + kHybrid + ", filter_sql => 'status = ''active''', k => 2")),
	       "d1|7.1,d2|5.6");
	auto f = "{\"must\":[" + kU + "]}";
	auto head = "{\"prefetch\":[{\"query\":{\"text\":\"merger agreement\",\"model\":\"qdrant/bm25\"},\"using\":\"body_bm25\","
	            "\"filter\":" + f + ",\"limit\":100},{\"query\":[0.5,";
	Expect("hybrid request head", Body(0).substr(0, head.size()), head);
	Contains("hybrid request tail", Body(0),
	         "],\"using\":\"text_dense\",\"filter\":" + f + ",\"limit\":100}],\"query\":{\"rrf\":{}},\"filter\":" + f +
	             ",\"limit\":2,\"with_payload\":{\"include\":[\"document_id\",\"status\"]},\"with_vector\":false}");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("prefetch_k as given",
	       RunSql(user, Search("query => qdrant_rrf([" + kKeyword + ", " + kDense + "], prefetch_k => 50), k => 10", "document_id", "")),
	       "d1");
	Contains("prefetch limit 50", Body(0), "\"limit\":50}");
	Contains("top-level limit k, no filter without filter_sql", Body(0), "\"query\":{\"rrf\":{}},\"limit\":10,");
	Expect("hybrid request, no filter_sql: no filter and no params on any stage",
	       Body(0).substr(0, Body(0).find("{\"query\":[0.5,")),
	       "{\"prefetch\":[{\"query\":{\"text\":\"merger agreement\",\"model\":\"qdrant/bm25\"},\"using\":\"body_bm25\","
	       "\"limit\":50},");
	Contains("no stage carries a filter or a corpus", Body(0), "\"using\":\"text_dense\",\"limit\":50}]", "\"params\"");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("keyword, no filter_sql", RunSql(user, Search("query => " + kKeyword + ", k => 2", "document_id", "")), "d1");
	Expect("keyword request: whole-collection statistics, no filter", Body(0),
	       "{\"query\":{\"text\":\"merger agreement\",\"model\":\"qdrant/bm25\"},\"using\":\"body_bm25\",\"limit\":2,"
	       "\"with_payload\":{\"include\":[\"document_id\"]},\"with_vector\":false}");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("hybrid of two keyword branches",
	       RunSql(user, Search("query => qdrant_rrf([" + kKeyword + ", qdrant_bm25('title_bm25', 'deal')]), "
	                           "filter_sql => 'status = ''active''', k => 2",
	                           "document_id", "")),
	       "d1");
	Expect("each keyword prefetch with F and without params", Body(0),
	       "{\"prefetch\":[{\"query\":{\"text\":\"merger agreement\",\"model\":\"qdrant/bm25\"},\"using\":\"body_bm25\","
	       "\"filter\":" + f + ",\"limit\":100},{\"query\":{\"text\":\"deal\",\"model\":\"qdrant/bm25\"},\"using\":\"title_bm25\","
	       "\"filter\":" + f + ",\"limit\":100}],\"query\":{\"rrf\":{}},\"filter\":" + f +
	           ",\"limit\":2,\"with_payload\":{\"include\":[\"document_id\",\"status\"]},\"with_vector\":false}");

	// Sparse vector options: the declared options travel as query.options of every keyword level on that
	// vector, left out for a vector that declares none.
	const std::string options = "\"options\":{\"language\":\"english\",\"lowercase\":true,\"stopwords\":[\"the\"]}";
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("keyword with options", RunSql(user, Search("query => " + kKeyword + ", k => 2", "document_id", "", "tuned_docs")), "d1");
	Expect("keyword request with query.options", Body(0),
	       "{\"query\":{\"text\":\"merger agreement\",\"model\":\"qdrant/bm25\"," + options +
	           "},\"using\":\"body_bm25\",\"limit\":2,\"with_payload\":{\"include\":[\"document_id\"]},\"with_vector\":false}");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("hybrid with options",
	       RunSql(user, Search("query => qdrant_rrf([" + kKeyword + ", qdrant_bm25('title_bm25', 'deal')]), "
	                           "filter_sql => 'status = ''active''', k => 2",
	                           "document_id", "", "tuned_docs")),
	       "d1");
	Expect("options on the body_bm25 prefetch only", Body(0),
	       "{\"prefetch\":[{\"query\":{\"text\":\"merger agreement\",\"model\":\"qdrant/bm25\"," + options +
	           "},\"using\":\"body_bm25\",\"filter\":" + f +
	           ",\"limit\":100},{\"query\":{\"text\":\"deal\",\"model\":\"qdrant/bm25\"},\"using\":\"title_bm25\","
	           "\"filter\":" + f + ",\"limit\":100}],\"query\":{\"rrf\":{}},\"filter\":" + f +
	           ",\"limit\":2,\"with_payload\":{\"include\":[\"document_id\",\"status\"]},\"with_vector\":false}");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("title_bm25 alone, no options declared",
	       RunSql(user, Search("query => qdrant_bm25('title_bm25', 'deal'), k => 2", "document_id", "", "tuned_docs")), "d1");
	Contains("no query.options", Body(0), "{\"query\":{\"text\":\"deal\",\"model\":\"qdrant/bm25\"},\"using\":\"title_bm25\"",
	         "\"options\"");

	// The local recheck of every hit.
	Backend().Reset();
	Backend().replies = {Reply(200, Hits("{\"id\":4,\"score\":0.5,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d4\","
	                                     "\"status\":\"draft\",\"owner_id\":7}}"))};
	Contains("a keyword hit outside U fails the statement",
	         RunSql(user, Search("query => " + kKeyword + ", filter_sql => 'status = ''active''', k => 2", "document_id", "")),
	         "search_schema_mismatch: ", "draft");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits("{\"id\":4,\"score\":0.5,\"payload\":{\"tenant_id\":\"acme\",\"document_id\":\"d4\","
	                                     "\"status\":\"draft\",\"owner_id\":7}}"))};
	Contains("a fused hit outside U fails the statement",
	         RunSql(user, Search("query => " + kHybrid + ", filter_sql => 'status = ''active''', k => 2", "document_id", "")),
	         "search_schema_mismatch: ", "draft");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Contains("more fused hits than k", RunSql(user, Search("query => " + kHybrid + ", k => 1")), "search_schema_mismatch: ");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1 + "," + kHit2))};
	Contains("more keyword hits than k", RunSql(user, Search("query => " + kKeyword + ", k => 1")), "search_schema_mismatch: ");

	// The node budget on filter_sql at keyword levels; a FALSE F sends nothing, keyword or dense.
	Expect("lower the node budget", RunSql(user, "SET GLOBAL search_max_filter_nodes = 2"), "");
	Backend().Reset();
	Contains("keyword filter_sql over the node budget",
	         RunSql(user, Search("query => " + kKeyword + ", filter_sql => 'status IN (''a'', ''b'') AND owner_id = 7 AND "
	                                                       "tenant_id = ''acme''', k => 2")),
	         "search_budget_exceeded: ");
	Expect("no request over the budget", Calls(), "0");
	for (auto query : {kKeyword, kHybrid, kDense}) {
		Expect("FALSE filter_sql, no rows: " + query.substr(0, 8),
		       RunSql(user, Search("query => " + query + ", filter_sql => 'status IN ()', k => 2")), "");
	}
	Expect("and no request", Calls(), "0");
	Expect("reset the node budget", RunSql(user, "RESET search_max_filter_nodes"), "");

	// The guarantee gate: before any other per-branch check and any I/O, prepare included.
	const std::string gate = "search_query_unsupported: keyword search is not enabled for this source";
	Backend().Reset();
	for (auto query : {kKeyword, kHybrid, std::string("qdrant_bm25('no_such', '')"), std::string("qdrant_rrf([") + kKeyword + "])"}) {
		auto refusal = RunSql(user, Search("query => " + query + ", k => 2", "document_id", "", "staged_docs"));
		Contains("gate: " + query.substr(0, 20), refusal, gate);
		Contains("gate names no backend: " + query.substr(0, 20), refusal, gate, "qdrant.internal");
	}
	Contains("gate at prepare", user.Prepare(Search("query => " + kKeyword, "document_id", "", "staged_docs"))->GetError(), gate);
	Expect("zero requests behind the gate", Calls(), "0");
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("dense search on the exact_isolated source",
	       RunSql(user, Search("query => " + kDense + ", k => 2", "document_id", "", "staged_docs")), "d1");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("dense-only fusion on the exact_isolated source",
	       RunSql(user, Search("query => qdrant_rrf([" + kDense + ", " + kDense + "]), k => 2", "document_id", "", "staged_docs")), "d1");
	Contains("dense-only fusion carries no corpus", Body(0), "\"query\":{\"rrf\":{}}", "\"params\"");

	// Every other refusal of contract section 2, in its wording, at bind, with zero requests.
	Backend().Reset();
	std::vector<std::pair<std::string, std::string>> refusals = {
	    {"NULL", "query must be qdrant_dense, qdrant_bm25 or qdrant_rrf"},
	    {"qdrant_bm25('body_bm25', NULL)", "query must be qdrant_dense, qdrant_bm25 or qdrant_rrf"},
	    {"qdrant_rrf([" + kKeyword + "])", "qdrant_rrf takes 2..4 branches"},
	    {"qdrant_rrf([qdrant_rrf([" + kKeyword + ", " + kDense + "]), " + kDense + "])", "qdrant_rrf branches must be qdrant_dense or qdrant_bm25"},
	    {"qdrant_bm25('text_dense', 'merger')", "qdrant_bm25 names a vector the relation does not declare as sparse"},
	    {"qdrant_dense('body_bm25', " + Vector(768) + ")", "qdrant_dense names a vector the relation does not declare"},
	    {"qdrant_bm25('body_bm25', ' \t ')", "the query text must be 1..4096 bytes"},
	    {"qdrant_bm25('body_bm25', repeat('a', 4097))", "the query text must be 1..4096 bytes"},
	    {"qdrant_rrf([" + kKeyword + ", " + kDense + "], prefetch_k => 1), k => 10", "prefetch_k must be in 10..1000"},
	    {"qdrant_rrf([" + kKeyword + ", " + kDense + "], prefetch_k => 1001)", "prefetch_k must be in 10..1000"},
	};
	for (auto &r : refusals) {
		Contains("refused: " + r.first.substr(0, 40), RunSql(user, Search("query => " + r.first)),
		         "search_query_unsupported: " + r.second);
	}
	Contains("a hand-spelled struct of the old three-field shape does not bind",
	         RunSql(user, Search("query => {'kind': 'bm25', 'vector_name': 'body_bm25', 'vector': NULL::FLOAT[]}")),
	         "Binder Error: No function matches");
	Expect("zero requests for every refusal", Calls(), "0");
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("a hand-spelled keyword value goes through the same checks",
	       RunSql(user, Search("query => {'kind': 'bm25', 'vector_name': 'body_bm25', 'vector': NULL, 'text': 'merger', "
	                           "'prefetch_k': NULL, 'branches': NULL}, k => 2",
	                           "document_id", "")),
	       "d1");
	Contains("and builds the keyword request", Body(0), "{\"query\":{\"text\":\"merger\",\"model\":\"qdrant/bm25\"},\"using\":\"body_bm25\"");

	// The keyword and fusion limits; standalone, the one connection is the owner's and sets them.
	Expect("two branches at most", RunSql(user, "SET GLOBAL search_max_fusion_branches = 2"), "");
	Expect("five bytes of text at most", RunSql(user, "SET GLOBAL search_max_query_text_bytes = 5"), "");
	Expect("prefetch_k 50 at most", RunSql(user, "SET GLOBAL search_max_prefetch_k = 50"), "");
	Backend().Reset();
	Contains("search_max_fusion_branches", RunSql(user, Search("query => qdrant_rrf([" + kDense + "," + kDense + "," + kDense + "])")),
	         "search_query_unsupported: qdrant_rrf takes 2..2 branches");
	Contains("search_max_query_text_bytes", RunSql(user, Search("query => qdrant_bm25('body_bm25', 'merger')")),
	         "search_query_unsupported: the query text must be 1..5 bytes");
	Expect("zero requests over the keyword and fusion limits", Calls(), "0");
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("default prefetch_k capped by search_max_prefetch_k",
	       RunSql(user, Search("query => qdrant_rrf([qdrant_bm25('body_bm25', 'deal'), " + kDense + "]), k => 10", "document_id", "")), "d1");
	Contains("prefetch limit 50", Body(0), "\"limit\":50}");
	for (auto name : {"search_max_fusion_branches", "search_max_query_text_bytes", "search_max_prefetch_k"}) {
		Expect(std::string("reset ") + name, RunSql(user, std::string("RESET ") + name), "");
	}
	Expect("the request budget covers the whole body", RunSql(user, "SET GLOBAL search_max_request_bytes = 1024"), "");
	Backend().Reset();
	Contains("a keyword request over search_max_request_bytes",
	         RunSql(user, Search("query => qdrant_bm25('body_bm25', repeat('a', 1500))")), "search_budget_exceeded: ");
	Expect("is never sent", Calls(), "0");
	Expect("reset the request budget", RunSql(user, "RESET search_max_request_bytes"), "");

	// The text as a prepared parameter: checked at every execution.
	Expect("prepare with the text as a parameter",
	       RunSql(user, "PREPARE kw AS " + Search("query => qdrant_bm25('body_bm25', ?), k => 2", "document_id", "")), "");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits(kHit1))};
	Expect("execute binds the text", RunSql(user, "EXECUTE kw('merger')"), "d1");
	Contains("the bound text reached the request", Body(0), "{\"query\":{\"text\":\"merger\",");
	Backend().Reset();
	Contains("a blank text refused at execution", RunSql(user, "EXECUTE kw('   ')"),
	         "search_query_unsupported: the query text must be 1..4096 bytes");
	Contains("a NULL text refused at execution", RunSql(user, "EXECUTE kw(NULL)"),
	         "search_query_unsupported: query must be qdrant_dense, qdrant_bm25 or qdrant_rrf");
	Expect("and sends nothing", Calls(), "0");

	// Transport failures of keyword and hybrid requests: a retryable status retried, the others coded.
	Backend().Reset();
	Backend().replies = {Reply(503, "busy"), Reply(200, Hits(kHit1))};
	Expect("a keyword search retried after a 503", RunSql(user, Search("query => " + kKeyword + ", k => 2", "document_id", "")), "d1");
	Expect("two requests", Calls(), "2");
	Expect("the retry sends the same body", Body(1), Body(0));
	Backend().Reset();
	Backend().replies = {Reply(400, "{\"status\":{\"error\":\"bad request test-key\"}}")};
	auto rejected = RunSql(user, Search("query => " + kHybrid + ", k => 2", "document_id", ""));
	Contains("a hybrid search answered 400", rejected, "search_source_unavailable: the search source is not available");
	Contains("names neither the reply nor the key", rejected, "search_source_unavailable", "test-key");
	Expect("a 400 is not retried", Calls(), "1");
	Backend().Reset();
	Backend().replies = {Broken(duckdb_qdrant::Failure::Timeout)};
	Contains("a keyword search timed out", RunSql(user, Search("query => " + kKeyword + ", k => 2", "document_id", "")),
	         "search_deadline_exceeded: the search source did not answer in time");
	Backend().Reset();
	Backend().replies = {Broken(duckdb_qdrant::Failure::TooLarge)};
	Contains("a keyword response too large", RunSql(user, Search("query => " + kKeyword + ", k => 2", "document_id", "")),
	         "search_budget_exceeded: the search response is larger than search_max_response_bytes");
	Backend().Reset();
	Backend().replies = {Reply(200, Hits("{\"id\":1,\"payload\":{\"document_id\":\"d1\"}}"))};
	Contains("a malformed keyword response", RunSql(user, Search("query => " + kKeyword + ", k => 2", "document_id", "")),
	         "search_schema_mismatch: ");

	// The guarantee is re-checked at execution: a statement prepared on a filtered_retrieval source is refused
	// once the same alias is re-attached as exact_isolated, with no request.
	Expect("prepare a keyword search to outlive its source",
	       RunSql(user, "PREPARE regate AS " + Search("query => " + kKeyword + ", k => 2", "document_id", "")), "");
	Expect("detach the source", RunSql(user, "DETACH search_docs"), "");
	Expect("re-attach the alias as exact_isolated", e.Attach("search_docs", staged), "");
	Backend().Reset();
	Contains("the prepared keyword search is refused at execution", RunSql(user, "EXECUTE regate"), gate);
	Expect("and sends nothing", Calls(), "0");
	return Finish();
}
