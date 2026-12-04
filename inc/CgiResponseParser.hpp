#ifndef CGI_RESPONSE_PARSER_HPP
#define CGI_RESPONSE_PARSER_HPP

#include <string>
#include <vector>
#include <utility>

// Parsed CGI metadata; HTTP serialization belongs to the core.
struct CgiResponse {
    enum Type { 
        DOCUMENT, 
        LOCAL_REDIRECT, 
        CLIENT_REDIRECT, 
        REDIRECT_DOCUMENT 
    };

    typedef std::vector<std::pair<std::string, std::string> > Headers;
    Type type;
    int status;
    std::string reason;
    Headers headers;
    std::string location;
    std::string body;

    CgiResponse();
};

class CgiResponseParser {
public:
    enum Result { 
        OK, 
        INVALID, 
        HEADER_LIMIT 
    };

    CgiResponseParser();
    ~CgiResponseParser();
    // Leave response unchanged on a validation failure.
    Result parse(const std::string& raw, CgiResponse& response) const;
private:
    CgiResponseParser(const CgiResponseParser&);
    CgiResponseParser& operator=(const CgiResponseParser&);
};
#endif
