#pragma once
// Minimal HTTP client for a TissDB server (quanta_tissu), scoped to one database.
//
// TissDB behaviours accounted for (see python/.../tissdb_client.py for details):
//  * "params" in query bodies is ignored by the server -> values are inlined
//    as TissQL literals via TissDBClient::literal().
//  * LIMIT is not applied by the server -> callers limit results.
//  * Writing to a missing collection poisons the WAL so the server cannot
//    restart -> writes are refused unless the collection is known to exist.
//  * Creating indexes prevents restart -> no index API is exposed.
// POSIX sockets only (Linux/macOS).

#include "knowledge_base/Json.h"

#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace quanta::kb {

class TissDBError : public std::runtime_error {
public:
    explicit TissDBError(const std::string& msg, int status = 0)
        : std::runtime_error(msg), status_(status) {}
    int status() const { return status_; }

private:
    int status_;
};

constexpr const char* kDefaultTissDBHost = "127.0.0.1";
constexpr int kDefaultTissDBPort = 9876;
constexpr int kDefaultTissDBTimeoutMs = 10000;

struct ClientConfig {
    std::string host = kDefaultTissDBHost;
    int port = kDefaultTissDBPort;
    std::string database = "knowledge_base";
    std::string token = "static_test_token";
    int timeoutMs = kDefaultTissDBTimeoutMs;

    // Reads QS_KB_HOST, QS_KB_PORT, QS_KB_DB, QS_KB_TOKEN, QS_KB_TIMEOUT (seconds).
    static ClientConfig fromEnv();
};

struct HttpResponse {
    int status = 0;
    std::string body;
};

class TissDBClient {
public:
    explicit TissDBClient(ClientConfig config = ClientConfig::fromEnv());

    const ClientConfig& config() const { return config_; }
    std::string baseUrl() const;

    // Server / database
    bool health();
    std::vector<std::string> listDatabases();
    bool databaseExists();
    bool createDatabase();  // true if newly created

    // Collections
    std::vector<std::string> listCollections();
    bool createCollection(const std::string& name);  // true if newly created

    // Documents. Returned documents include "_id".
    std::optional<Json> get(const std::string& collection, const std::string& id);
    void put(const std::string& collection, const std::string& id, const Json& document);
    bool remove(const std::string& collection, const std::string& id);

    // Queries
    std::vector<Json> query(const std::string& tissql);
    // SELECT * FROM collection WHERE f1 IN (...) AND f2 IN (...) [ORDER BY ...].
    // Each map entry is a field and the values it may equal (OR-ed); an empty
    // value list matches nothing.
    using Where = std::map<std::string, std::vector<std::string>>;
    std::vector<Json> select(const std::string& collection, const Where& where = {},
                             const std::string& orderBy = "", bool descending = false);

    // TissQL literal quoting ('' doubles embedded quotes).
    static std::string literal(const std::string& value);
    static std::string literal(double value);
    // Validation (throw std::invalid_argument).
    static const std::string& validateName(const std::string& name, const std::string& what);
    static const std::string& validateIdentifier(const std::string& name);

    // Low-level request; exposed for advanced use and tests.
    HttpResponse request(const std::string& method, const std::string& path,
                         const std::string& body = "", bool auth = true);

private:
    void ensureCollectionExists(const std::string& collection);

    ClientConfig config_;
    std::set<std::string> knownCollections_;
};

}  // namespace quanta::kb
