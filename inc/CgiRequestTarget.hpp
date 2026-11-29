#ifndef CGI_REQUEST_TARGET_HPP
#define CGI_REQUEST_TARGET_HPP

#include "Request.hpp"

// The parser retains the original target in getRequest(), but decodes getQuery().
// Synthetic requests without a target must supply an already raw query.
inline std::string cgiRawQuery(const Request& request) {
    const std::string& target = request.getRequest();
    if (target.empty())
        return request.getQuery();
    const std::size_t separator = target.find('?');
    return separator == std::string::npos ? std::string() : target.substr(separator + 1);
}

#endif
