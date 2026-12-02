#include "../inc/CgiResponseParser.hpp"

CgiResponse::CgiResponse() : type(DOCUMENT), status(200) {}
CgiResponseParser::CgiResponseParser() {}
CgiResponseParser::~CgiResponseParser() {}

// HTTP field names are ASCII tokens.
static bool token(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || std::string("!#$%&'*+-.^_`|~").find(c) != std::string::npos;
}

static std::string lower(std::string s) {
    for (std::size_t i = 0; i < s.size(); ++i)
        if (s[i] >= 'A' && s[i] <= 'Z') 
            s[i] += 'a' - 'A';
    return s;
}

static std::string trim(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, s.find_last_not_of(" \t") - a + 1);
}

static bool safeValue(const std::string& s) {
    for (std::size_t i = 0; i < s.size(); ++i) {
        unsigned char c = s[i];
        if ((c < 32 && c != 9) || c == 127) 
            return false;
    }
    return true;
}

static bool statusValue(const std::string& s, CgiResponse& r) {
    if (s.size() < 5 || s[3] != ' ') 
        return false;
    for (std::size_t i = 0; i < 3; ++i)
        if (s[i] < '0' || s[i] > '9') 
            return false;
    r.status = (s[0] -'0') *100 + (s[1] -'0') * 10 + s[2] - '0';
    r.reason = trim(s.substr(4));
    return r.status >= 200 && r.status <= 599 && !r.reason.empty();
}

// Reject framing and hop-by-hop fields; the HTTP layer owns them.
static bool forbidden(const std::string& n) {
    return n == "connection" || n == "transfer-encoding" || n == "keep-alive" ||
        n == "upgrade" || n == "trailer" || n == "te" || n == "proxy-connection";
}

// Consume a nonempty MIME token.
static bool mimeToken(const std::string& s, std::size_t& pos) {
    const std::size_t start = pos;
    while (pos < s.size() && token(s[pos]))
        ++pos;
    return pos != start;
}

static void skipSpace(const std::string& s, std::size_t& pos) {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t'))
        ++pos;
}

// Validate type/subtype and token or quoted parameter values.
static bool mediaType(const std::string& s) {
    std::size_t pos = 0;
    if (!mimeToken(s, pos) || pos == s.size() || s[pos++] != '/' || !mimeToken(s, pos))
        return false;
    while (pos < s.size()) {
        skipSpace(s, pos);
        if (pos == s.size()) 
            return true;
        if (s[pos++] != ';') 
            return false;
        skipSpace(s, pos);
        if (!mimeToken(s, pos)) 
            return false;
        skipSpace(s, pos);
        if (pos == s.size() || s[pos++] != '=') 
            return false;
        skipSpace(s, pos);
        if (pos == s.size()) 
            return false;
        if (s[pos] != '"') {
            if (!mimeToken(s, pos)) 
                return false;
        } else {
            ++pos;
            while (pos < s.size() && s[pos] != '"') {
                if (s[pos] == '\\') {
                    ++pos;
                    if (pos == s.size()) 
                        return false;
                }
                ++pos;
            }
            if (pos == s.size()) 
                return false;
            ++pos;
        }
    }
    return true;
}

static bool alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool digit(char c) { 
    return c >= '0' && c <= '9'; 
}

static bool hexDigit(char c) {
    return digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// Check URI characters and percent escapes, without decoding the target.
static bool uriCharacters(const std::string& s) {
    bool fragment = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (c == '%') {
            if (s.size() - i < 3 || !hexDigit(s[i+1]) || !hexDigit(s[i+2])) 
                return false;
            i = i + 2;
        } else if (c == '#') {
            if (fragment) 
                return false;
            fragment = true;
        } else if (!alpha(c) && !digit(c) &&
            (c == '\0' || std::string("-._~:/?[]@!$&'()*+,;=").find(c) == std::string::npos))
            return false;
    }
    return true;
}

// Recognize an absolute URI; HTTP(S) additionally requires an authority.
static bool absoluteUri(const std::string& s) {
    const std::size_t p = s.find(':');
    if (p == std::string::npos || p == 0 || !alpha(s[0]) || p+1 == s.size()) 
        return false;
    for (std::size_t i = 1; i < p; ++i)
        if (!alpha(s[i]) && !digit(s[i]) && s[i] != '+' && s[i] != '-' && s[i] != '.') 
            return false;

    const std::string scheme = lower(s.substr(0, p));
    if (scheme == "http" || scheme == "https") {
        if (s.compare(p+1, 2, "//") != 0) 
            return false;
        const std::size_t start = p+3;
        if (start >= s.size() || s.find_first_of("/?#", start) == start) 
            return false;
    }
    return uriCharacters(s);
}

static bool localUri(const std::string& s) {
    return !s.empty() && s[0] == '/' && (s.size() == 1 || s[1] != '/') &&
        s.find('#') == std::string::npos && s.find_first_of("[]") == std::string::npos && uriCharacters(s);
}

// Parse LF or CRLF headers without altering binary body bytes.
CgiResponseParser::Result CgiResponseParser::parse(const std::string& raw, CgiResponse& response) const {
    CgiResponse r;
    bool status = false;
    bool type = false;
    bool location = false;
    bool length = false;
    bool extensionOnly = true;
    std::size_t pos = 0;
    std::size_t count = 0;

    while (true) {
        const std::size_t end = raw.find('\n', pos);
        if (end == std::string::npos) 
            return raw.size() > 65536 ? HEADER_LIMIT : INVALID;
        if (end >= 65536) 
            return HEADER_LIMIT;
        std::string line = raw.substr(pos, end-pos);
        pos = end + 1;
        if (!line.empty() && line[line.size()-1] == '\r') 
            line.erase(line.size()-1);
        if (line.empty()) 
            break;
        if (++count > 128) 
            return HEADER_LIMIT;

        const std::size_t colon = line.find(':');
        if (colon == 0 || colon == std::string::npos) 
            return INVALID;
        for (std::size_t i = 0; i < colon; ++i) 
            if (!token(line[i])) 
                return INVALID;

        const std::string name = lower(line.substr(0,colon));
        const std::string value = trim(line.substr(colon + 1));
        if (!safeValue(value) || forbidden(name)) 
            return INVALID;
        if (name == "status") {
            if (status || !statusValue(value,r)) 
                return INVALID;
            status = true;
        } else if (name == "content-length") {
            if (length || value.empty()) 
                return INVALID;
            for (std::size_t i=0;i<value.size();++i) 
                if (value[i]<'0'||value[i]>'9') 
                    return INVALID;
            length = true; // Ignore script framing; HTTP computes actual length.
        } else {
            if (name == "content-type") {
                if (type || !mediaType(value)) 
                    return INVALID;
                type = true;
            }
            if (name == "location") {
                if (location || (!localUri(value) && !absoluteUri(value))) 
                    return INVALID;
                location = true;
                r.location = value;
            }
            if (name != "location" && name.compare(0, 2, "x-") != 0)
                extensionOnly = false;
            r.headers.push_back(std::make_pair(name,value));
        }
    }
    r.body = raw.substr(pos);
    if (location && !status && !type) {
        if (!r.body.empty() || length) 
            return INVALID;
        if (localUri(r.location)) {
            if (count != 1) 
                return INVALID;
            r.type = CgiResponse::LOCAL_REDIRECT;
            r.status = 0;
        } else if (absoluteUri(r.location) && extensionOnly) {
            r.type = CgiResponse::CLIENT_REDIRECT;
            r.status = 302;
        } else 
            return INVALID;
    } else if (location && status && type && r.status >= 300 && r.status < 400 && absoluteUri(r.location)) {
        r.type = CgiResponse::REDIRECT_DOCUMENT;
    } else if (!type || location) 
        return INVALID;
    if ((r.status == 204 || r.status == 205 || r.status == 304) && !r.body.empty()) 
        return INVALID;
    response = r;
    return OK;
}
