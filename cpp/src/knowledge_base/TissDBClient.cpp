#include "knowledge_base/TissDBClient.h"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <regex>
#include <sys/socket.h>
#include <unistd.h>

namespace quanta::kb {

namespace {

std::string envOr(const char* name, const std::string& def) {
    const char* v = std::getenv(name);
    return (v && *v) ? std::string(v) : def;
}

std::string trimmed(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    size_t e = s.find_last_not_of(" \t\r\n");
    return b == std::string::npos ? "" : s.substr(b, e - b + 1);
}

// RAII socket.
struct Socket {
    int fd = -1;
    ~Socket() {
        if (fd >= 0) ::close(fd);
    }
};

int remainingMs(const std::chrono::steady_clock::time_point& deadline) {
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
        deadline - std::chrono::steady_clock::now());
    return left.count() > 0 ? static_cast<int>(left.count()) : 0;
}

void waitFor(int fd, short events, const std::chrono::steady_clock::time_point& deadline,
             const std::string& what) {
    pollfd p{fd, events, 0};
    while (true) {
        int ms = remainingMs(deadline);
        if (ms == 0) throw TissDBError("Timed out " + what);
        int r = ::poll(&p, 1, ms);
        if (r > 0) return;
        if (r == 0) throw TissDBError("Timed out " + what);
        if (errno != EINTR) throw TissDBError("poll() failed " + what + ": " + std::strerror(errno));
    }
}

std::vector<std::string> stringList(const Json& arr) {
    std::vector<std::string> out;
    if (arr.isArray()) {
        for (const auto& v : arr.asArray()) {
            if (v.isString()) out.push_back(v.asString());
        }
    }
    return out;
}

}  // namespace

ClientConfig ClientConfig::fromEnv() {
    ClientConfig c;
    c.host = envOr("QS_KB_HOST", c.host);
    c.port = std::stoi(envOr("QS_KB_PORT", std::to_string(c.port)));
    c.database = envOr("QS_KB_DB", c.database);
    c.token = envOr("QS_KB_TOKEN", c.token);
    c.timeoutMs = static_cast<int>(std::stod(envOr("QS_KB_TIMEOUT", "10")) * 1000);
    return c;
}

TissDBClient::TissDBClient(ClientConfig config) : config_(std::move(config)) {
    validateName(config_.database, "database name");
}

std::string TissDBClient::baseUrl() const {
    return "http://" + config_.host + ":" + std::to_string(config_.port);
}

// ------------------------------------------------------------------ validation
const std::string& TissDBClient::validateName(const std::string& name, const std::string& what) {
    static const std::regex re("^[A-Za-z0-9_][A-Za-z0-9_.\\-]{0,127}$");
    if (!std::regex_match(name, re)) {
        throw std::invalid_argument("Invalid " + what + " '" + name +
                                    "': use 1-128 characters from A-Z a-z 0-9 _ . - "
                                    "and do not start with '.' or '-'");
    }
    return name;
}

const std::string& TissDBClient::validateIdentifier(const std::string& name) {
    static const std::regex re("^[A-Za-z_][A-Za-z0-9_]*$");
    if (!std::regex_match(name, re)) {
        throw std::invalid_argument("Invalid TissQL identifier '" + name + "'");
    }
    return name;
}

std::string TissDBClient::literal(const std::string& value) {
    std::string out = "'";
    for (char c : value) {
        if (c == '\'') out += "''";
        else out += c;
    }
    out += "'";
    return out;
}

std::string TissDBClient::literal(double value) {
    if (!std::isfinite(value)) throw std::invalid_argument("NaN/Infinity cannot be used in TissQL");
    char buf[32];
    if (value == std::floor(value) && std::fabs(value) < 1e15) {
        std::snprintf(buf, sizeof(buf), "%.0f", value);
    } else {
        std::snprintf(buf, sizeof(buf), "%.17g", value);
    }
    return buf;
}

// ------------------------------------------------------------------------ HTTP
HttpResponse TissDBClient::request(const std::string& method, const std::string& path,
                                   const std::string& body, bool auth) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(config_.timeoutMs);
    const std::string where = " talking to TissDB at " + baseUrl();

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    int gai = ::getaddrinfo(config_.host.c_str(), std::to_string(config_.port).c_str(), &hints, &res);
    if (gai != 0) {
        throw TissDBError("Cannot resolve " + config_.host + ": " + ::gai_strerror(gai));
    }

    Socket sock;
    std::string lastError = "no addresses";
    for (addrinfo* ai = res; ai; ai = ai->ai_next) {
        int fd = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        int flags = ::fcntl(fd, F_GETFL, 0);
        ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        int rc = ::connect(fd, ai->ai_addr, ai->ai_addrlen);
        if (rc < 0 && errno == EINPROGRESS) {
            try {
                waitFor(fd, POLLOUT, deadline, "connecting" + where);
            } catch (const TissDBError&) {
                ::close(fd);
                ::freeaddrinfo(res);
                throw;
            }
            int err = 0;
            socklen_t len = sizeof(err);
            ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
            rc = err == 0 ? 0 : -1;
            errno = err;
        }
        if (rc == 0) {
            sock.fd = fd;
            break;
        }
        lastError = std::strerror(errno);
        ::close(fd);
    }
    ::freeaddrinfo(res);
    if (sock.fd < 0) throw TissDBError("Cannot reach TissDB at " + baseUrl() + ": " + lastError);

    std::string req = method + " " + path + " HTTP/1.1\r\n";
    req += "Host: " + config_.host + ":" + std::to_string(config_.port) + "\r\n";
    if (auth) req += "Authorization: Bearer " + config_.token + "\r\n";
    if (!body.empty() || method == "POST" || method == "PUT") {
        req += "Content-Type: application/json\r\n";
        req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    req += "Connection: close\r\n\r\n";
    req += body;

    size_t sent = 0;
    while (sent < req.size()) {
        ssize_t n = ::send(sock.fd, req.data() + sent, req.size() - sent, MSG_NOSIGNAL);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            waitFor(sock.fd, POLLOUT, deadline, "sending request" + where);
        } else {
            throw TissDBError(std::string("send() failed") + where + ": " + std::strerror(errno));
        }
    }

    // The server always closes the connection, so read until EOF (or until
    // Content-Length bytes of body have arrived).
    std::string raw;
    char buf[8192];
    size_t headerEnd = std::string::npos;
    long contentLength = -1;
    while (true) {
        if (headerEnd != std::string::npos && contentLength >= 0 &&
            raw.size() >= headerEnd + 4 + static_cast<size_t>(contentLength)) {
            break;
        }
        ssize_t n = ::recv(sock.fd, buf, sizeof(buf), 0);
        if (n > 0) {
            raw.append(buf, static_cast<size_t>(n));
            if (headerEnd == std::string::npos) {
                headerEnd = raw.find("\r\n\r\n");
                if (headerEnd != std::string::npos) {
                    std::string headers = raw.substr(0, headerEnd);
                    for (auto& ch : headers) ch = static_cast<char>(std::tolower(ch));
                    auto p = headers.find("\r\ncontent-length:");
                    if (p != std::string::npos) {
                        contentLength = std::strtol(headers.c_str() + p + 17, nullptr, 10);
                    }
                }
            }
        } else if (n == 0) {
            break;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            waitFor(sock.fd, POLLIN, deadline, "waiting for response" + where);
        } else {
            throw TissDBError(std::string("recv() failed") + where + ": " + std::strerror(errno));
        }
    }

    if (headerEnd == std::string::npos) throw TissDBError("Malformed HTTP response" + where);
    HttpResponse out;
    // Status line: HTTP/1.1 200 OK
    auto sp = raw.find(' ');
    if (sp == std::string::npos || sp > headerEnd) throw TissDBError("Malformed status line" + where);
    out.status = std::atoi(raw.c_str() + sp + 1);
    out.body = raw.substr(headerEnd + 4);
    if (contentLength >= 0 && out.body.size() > static_cast<size_t>(contentLength)) {
        out.body.resize(static_cast<size_t>(contentLength));
    }
    return out;
}

namespace {
[[noreturn]] void raiseFor(const HttpResponse& r, const std::string& action) {
    throw TissDBError(action + " failed with HTTP " + std::to_string(r.status) + ": " +
                          trimmed(r.body),
                      r.status);
}
}  // namespace

// --------------------------------------------------------------------- server
bool TissDBClient::health() {
    try {
        return request("GET", "/_health", "", false).status == 200;
    } catch (const TissDBError&) {
        return false;
    }
}

std::vector<std::string> TissDBClient::listDatabases() {
    auto r = request("GET", "/_databases");
    if (r.status != 200) raiseFor(r, "Listing databases");
    return stringList(Json::parse(r.body));
}

bool TissDBClient::databaseExists() {
    for (const auto& db : listDatabases()) {
        if (db == config_.database) return true;
    }
    return false;
}

bool TissDBClient::createDatabase() {
    if (databaseExists()) return false;
    auto r = request("PUT", "/" + config_.database);
    if (r.status != 200 && r.status != 201) raiseFor(r, "Creating database '" + config_.database + "'");
    return true;
}

// ---------------------------------------------------------------- collections
std::vector<std::string> TissDBClient::listCollections() {
    auto r = request("GET", "/" + config_.database + "/_collections");
    if (r.status != 200) raiseFor(r, "Listing collections");
    auto names = stringList(Json::parse(r.body));
    knownCollections_ = std::set<std::string>(names.begin(), names.end());
    return names;
}

bool TissDBClient::createCollection(const std::string& name) {
    validateIdentifier(name);
    auto r = request("PUT", "/" + config_.database + "/" + name);
    if (r.status != 200 && r.status != 201) raiseFor(r, "Creating collection '" + name + "'");
    knownCollections_.insert(name);
    return r.status == 201;
}

void TissDBClient::ensureCollectionExists(const std::string& collection) {
    validateIdentifier(collection);
    if (knownCollections_.count(collection)) return;
    listCollections();
    if (!knownCollections_.count(collection)) {
        throw TissDBError("Collection '" + collection + "' does not exist in database '" +
                          config_.database +
                          "'. Refusing to write: TissDB would log the write and then fail to "
                          "restart. Run the knowledge base setup first.");
    }
}

// ------------------------------------------------------------------ documents
std::optional<Json> TissDBClient::get(const std::string& collection, const std::string& id) {
    validateIdentifier(collection);
    validateName(id, "document id");
    auto r = request("GET", "/" + config_.database + "/" + collection + "/" + id);
    if (r.status == 404) return std::nullopt;
    if (r.status != 200) raiseFor(r, "Reading " + collection + "/" + id);
    return Json::parse(r.body);
}

void TissDBClient::put(const std::string& collection, const std::string& id, const Json& document) {
    ensureCollectionExists(collection);
    validateName(id, "document id");
    if (!document.isObject()) throw std::invalid_argument("Document must be a JSON object");
    Json body = document;
    body.erase("_id");
    auto r = request("PUT", "/" + config_.database + "/" + collection + "/" + id, body.dump());
    if (r.status != 200) raiseFor(r, "Writing " + collection + "/" + id);
}

bool TissDBClient::remove(const std::string& collection, const std::string& id) {
    ensureCollectionExists(collection);
    validateName(id, "document id");
    auto r = request("DELETE", "/" + config_.database + "/" + collection + "/" + id);
    if (r.status == 404) return false;
    if (r.status != 200 && r.status != 204) raiseFor(r, "Deleting " + collection + "/" + id);
    return true;
}

// -------------------------------------------------------------------- queries
std::vector<Json> TissDBClient::query(const std::string& tissql) {
    Json body = Json::Object{{"query", Json(tissql)}};
    auto r = request("POST", "/" + config_.database + "/_query", body.dump());
    if (r.status != 200) raiseFor(r, "Query");
    Json parsed = Json::parse(r.body);
    if (!parsed.isArray()) throw TissDBError("Query returned non-array JSON");
    return parsed.asArray();
}

std::vector<Json> TissDBClient::select(const std::string& collection, const Where& where,
                                       const std::string& orderBy, bool descending) {
    validateIdentifier(collection);
    std::string sql = "SELECT * FROM " + collection;
    std::vector<std::string> clauses;
    for (const auto& [field, values] : where) {
        validateIdentifier(field);
        if (values.empty()) return {};
        std::string clause;
        for (size_t i = 0; i < values.size(); ++i) {
            if (i) clause += " OR ";
            clause += field + " = " + literal(values[i]);
        }
        clauses.push_back(values.size() > 1 ? "(" + clause + ")" : clause);
    }
    for (size_t i = 0; i < clauses.size(); ++i) {
        sql += (i == 0 ? " WHERE " : " AND ") + clauses[i];
    }
    if (!orderBy.empty()) {
        validateIdentifier(orderBy);
        sql += " ORDER BY " + orderBy + (descending ? " DESC" : " ASC");
    }
    return query(sql);
}

}  // namespace quanta::kb
