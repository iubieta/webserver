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

static bool absoluteUri(const std::string& s) {
    const std::size_t p = s.find(':');
    if (p == std::string::npos || p == 0) 
        return false;

    const char first = lower(s.substr(0,1))[0];
    if (first < 'a' || first > 'z') 
        return false;
    for (std::size_t i = 1; i < p; ++i) {
        char c = lower(s.substr(i,1))[0];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.')) 
            return false;
    }
    return p + 1 < s.size();
}

// Parse LF or CRLF headers without altering binary body bytes.
CgiResponseParser::Result CgiResponseParser::parse(const std::string& raw, CgiResponse& response) const {
    CgiResponse r;
    bool status = false;
    bool type = false;
    bool location = false;
    bool length = false;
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
        const std::string value = trim(line.substr(colon+1));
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
                if (type || value.empty()) 
                    return INVALID;
                type = true;
            }
            if (name == "location") {
                if (location || value.empty() || value.find_first_of(" \t") != std::string::npos) 
                    return INVALID;
                location = true;
                r.location = value;
            }
            r.headers.push_back(std::make_pair(name,value));
        }
    }
    r.body = raw.substr(pos);
    if (location && !status && !type) {
        if (count != 1 || !r.body.empty()) 
            return INVALID;
        if (r.location[0] == '/' && (r.location.size()==1 || r.location[1]!='/') && r.location.find('#')==std::string::npos) {
            r.type = CgiResponse::LOCAL_REDIRECT;
            r.status = 0;
        } else if (absoluteUri(r.location)) {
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
