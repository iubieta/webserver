// Processor.cpp
// -----------------------------------------------------------------------------

#include <cerrno>
#include <cstring>
#include <string>
#include <vector>
#include <sstream>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

#include "../inc/Processor.hpp"
#include "../inc/path_utils.hpp"
#include "../inc/log_macros.hpp"

// Builders --------------------------------------------------------------------
// The builder has the server configs corresponding to the connection as input
Processor::Processor(const ServerConfig* serv_cfg):
	serv_cfg_(serv_cfg)
{}

Processor::~Processor() {}

// Private methods -------------------------------------------------------------

// Resolves the whole path to useful one
std::string Processor::resolvePath(const Request& req) const
{
	std::string new_path;
	new_path = PathUtils::normalizePath(req.getPath());
	return new_path;
}

// Check if the specified method is allowed in the configuration
bool Processor::methodIsAllowed(const Request& req,
	const LocationConfig& cfg) const
{
	const std::string& method = req.getMethod();
	std::vector<std::string>::const_iterator it;
	std::vector<std::string>::const_iterator ite = cfg.getMethods().end();
	for (it = cfg.getMethods().begin(); it != ite; ++it) {
		if (*it == method) {
			return true;
		}
	}
	return false;
}

// Check if content-length is greater than max-body-size
int Processor::checkContentLength(const Request& req,
	const LocationConfig& cfg) const
{
	const std::string *content_len_str = req.getHeader("content-length");
	// Whithout content-length header the body size must be checked later
	if (content_len_str == NULL)
		return 0;

	std::stringstream stream(*content_len_str);
	size_t	content_len;

	if (!(stream >> content_len) || !stream.eof())
		return 1;

	if (cfg.getClientMax() > 0 && content_len > cfg.getClientMax())
		return 2;

	return 0;
}


int methodSwitch(const std::string& method) 
{
	if (method == "GET")
		return 1;
	if (method == "POST")
		return 2;
	if (method == "DELETE")
		return 3;
	if (method == "HEAD")
		return 4;
	return 0;
}

// Check the undecoded request path, not the normalized CGI target.
bool Processor::hasEncodedSlash(const std::string& raw_path) const
{
    for (std::string::size_type i = 0; i + 2 < raw_path.size(); ++i) {
        if (raw_path[i] == '%' && raw_path[i + 1] == '2'
            && (raw_path[i + 2] == 'F' || raw_path[i + 2] == 'f'))
            return true;
    }
    return false;
}

// Fail closed on symbolic links at any component, including the document root.
// This is a routing-time check, NOT an atomic guarantee against concurrent
// filesystem replacement before a later execve(path).
bool Processor::cgiScriptPathAllowed(const std::string& disk_path) const
{
    if (disk_path.empty() || disk_path[0] != '/')
        return false;
    std::string::size_type start = 1;
    while (start < disk_path.size()) {
        const std::string::size_type end = disk_path.find('/', start);
        const bool last = end == std::string::npos;
        const std::string prefix = last ? disk_path : disk_path.substr(0, end);
        const int flags = O_RDONLY | O_NONBLOCK | O_NOFOLLOW | (last ? 0 : O_DIRECTORY);
        const int fd = open(prefix.c_str(), flags);
        if (fd < 0)
            return false;
        close(fd);
        if (last)
            return true;
        start = end + 1;
        if (start == disk_path.size())
            return false;
    }
    return false;
}

bool Processor::setCgiHandlerIfConfigured(const std::string& disk_path,
    const LocationConfig& cfg, Decision& decision) const
{
    const std::string::size_type slash = disk_path.find_last_of('/');
    const std::string::size_type filename_start = (slash == std::string::npos) ? 0 : slash + 1;
    const std::string::size_type dot = disk_path.find_last_of('.');

    // A dot in a parent directory or at the start of a hidden filename
    // does not identify a file extension.
    if (dot == std::string::npos || dot <= filename_start)
        return false;

    const std::string extension = disk_path.substr(dot);
	LOG_DEBUG("Processor: cgi extension -> " << extension);
    const std::string* interpreter = cfg.getCgiInterprete(extension);
    if (interpreter == NULL) {
        return false;
	}
	LOG_DEBUG("Processor: cgi interpreter -> " << *interpreter);

    decision.setCgiInterpreter(*interpreter);
    decision.setHandler(CGI);
    return true;
}

// Keep the existing root + URI mapping used by Processor.
std::string Processor::joinRootAndUri(const std::string& root,
    const std::string& uri) const
{
    if (!root.empty() && root[root.size() - 1] == '/' && !uri.empty() && uri[0] == '/')
        return root.substr(0, root.size() - 1) + uri;
    return root + uri;
}

// Resolve a CGI script embedded in a longer URI (RFC 3875 PATH_INFO).
// Only candidates in the already-selected location are eligible: a suffix
// must never change the routing, allowed methods or CGI interpreter policy.
bool Processor::resolveCgiPathInfo(const std::string& target,
    const LocationConfig& cfg, Decision& decision) const
{
    std::string::size_type boundary = target.rfind('/');
    const std::string root = PathUtils::resolveRoot(&cfg, serv_cfg_);

    while (boundary != std::string::npos && boundary > 0) {
        const std::string script_uri = target.substr(0, boundary);
        if (PathUtils::findLocation(script_uri, *serv_cfg_) == &cfg) {
            const std::string script_disk = joinRootAndUri(root, script_uri);
            struct stat candidate_stat;
            if (stat(script_disk.c_str(), &candidate_stat) == 0
                && S_ISREG(candidate_stat.st_mode)
                && setCgiHandlerIfConfigured(script_disk, cfg, decision)) {
                const std::string info = target.substr(boundary);
                decision.setDiskPath(script_disk);
                decision.setCgiScriptName(script_uri);
                decision.setCgiPathInfo(info);
                // PATH_TRANSLATED is a URI-to-filesystem translation of
                // PATH_INFO, not a suffix appended to the script filename.
                const LocationConfig* info_cfg = PathUtils::findLocation(info, *serv_cfg_);
                decision.setCgiPathTranslated(joinRootAndUri(
                    PathUtils::resolveRoot(info_cfg, serv_cfg_), info));
                return true;
            }
        }
        boundary = script_uri.rfind('/');
    }
    return false;
}

// Public methods --------------------------------------------------------------
Decision Processor::procRequest(const Request& req) {
	LOG_DEBUG("Processor: processing request...");
	Decision	res;
	res.setServerConfig(serv_cfg_);
	std::string target = resolvePath(req);
	res.setTarget(target);
	LOG_DEBUG("Processor: target: " << res.getTarget());
	const LocationConfig* cfg = PathUtils::findLocation(target, *serv_cfg_);
	res.setLocationConfig(cfg);
	// If a location is find fill the allowed methods in Decision
	if (cfg)
	{
		const std::vector<std::string>& methods = cfg->getMethods();
		for (size_t i = 0; i < methods.size(); ++i) {
			res.addAllowedMethod(methods[i]);
		}
	}

	// Check request status
	if (req.getStatus() != OK)
	{
		res.setError(req.getStatus());
		LOG_WARNING("Processor: request error -> status: " << res.getStatus());
		return res;
	}

	// Path escapes the root ("/../x")
	if (target.empty())
	{
		res.setError(BAD_REQUEST);
		LOG_WARNING("Processor: target path scapes root -> " << BAD_REQUEST);
		return res;
	}

	// Configuration searching
	if (cfg == NULL)
	{
		res.setError(NOT_FOUND);
		LOG_WARNING("Processor: target path location not found -> " 
			<< res.getStatus());
		return res;
	}

	// If there is a return in the location process it
	if (cfg->getReturnSet()) {
		t_return ret = cfg->getReturn();
		res.setStatus(static_cast<e_status_code>(ret.code));
		res.setRedirURL(ret.destination);
		res.setHandler(REDIRECTION);
		LOG_DEBUG("Processor: REDIRECTION -> " 
			<< res.getStatus() << " " << res.getRedirURL());
		return res;
	}

	// Searchs request method in config allowed methods
	if (!methodIsAllowed(req, *cfg))
	{
		res.setError(METHOD_NOT_ALLOWED);
		LOG_DEBUG("Processor: METHOD NOT ALLOWED -> " << req.getMethod());
		return res;
	}

	// Resolves disk path: alias replaces location prefix, root is appended
	std::string disk_path;
	std::string base;
	std::string rest;
	if (cfg && cfg->getAliasSet()) {
		base = cfg->getAlias();
		rest = target.substr(cfg->getTarget().size());
	} else {
		base = PathUtils::resolveRoot(cfg, serv_cfg_);
		rest = target;
	}
	if (!base.empty() && base[base.size() - 1] == '/' && !rest.empty() && rest[0] == '/')
		disk_path = base.substr(0, base.size() - 1) + rest;
	else
		disk_path = base + rest;
	res.setDiskPath(disk_path);
	LOG_DEBUG("Processor: disk path: " << disk_path);


	// Target file handling
	struct stat stat_buf;
	// When target fails
	if (stat(disk_path.c_str(), &stat_buf) == -1)
	{
		int err = errno;
		LOG_DEBUG("Processor: stat error -> " << strerror(err));
		switch (err) {
			case EACCES: // Permission error
				res.setError(FORBIDDEN);
				return res;
			case ENOTDIR:
				// FALLTHROUGH
			case ENOENT : // File not found
                // A URI may have PATH_INFO after an existing CGI script.
                // Try that before treating POST as a new static file.
                if (resolveCgiPathInfo(target, *cfg, res)) {
                    if (hasEncodedSlash(req.getPath()))
                        res.setError(BAD_REQUEST);
                    return res;
                }
				// Any target with a configured CGI extension must answer
				// POST by running the interpreter, even if the script file
				// does not exist on disk yet.
				if (req.getMethod() == "POST"
					&& setCgiHandlerIfConfigured(disk_path, *cfg, res)) {
					res.setCgiScriptName(target);
					LOG_DEBUG("Processor: POST to missing CGI script -> CGI");
					if (hasEncodedSlash(req.getPath()))
						res.setError(BAD_REQUEST);
					return res;
				}
				// Post method -> Create file
				if (req.getMethod() == "POST") {
					res.setHandler(WRITE_FILE);
					LOG_DEBUG("Processor: POST method for non existing file -> CREATE FILE");
					return res;
				}

				// If GET or DELETE methods -> NOT FOUND
				res.setError(NOT_FOUND);
				return res;
			case ENAMETOOLONG:
				res.setError(URI_TOO_LONG);
				return res;
			default:
				res.setError(INTERNAL_ERROR);
				return res;
		}
	}
	// When target is a dir: checks for index or autoindex
	else if (S_ISDIR(stat_buf.st_mode))
	{
		LOG_DEBUG("Processor: path corresponds to a directory");
		switch (methodSwitch(req.getMethod())) 
		{
			case 4:// HEAD
			case 1: // GET
			{
				// Checks for "/" at the end; if not return a redir
				if (target[target.size() - 1] != '/')
				{
					std::string redir = target + "/";
					if (!req.getQuery().empty())
						redir += "?" + req.getQuery();
					res.setStatus(MOVED_PERMANENTLY);
					res.setRedirURL(redir);
					res.setHandler(REDIRECTION);
					LOG_DEBUG("Processor: REDIRECTION -> " 
						<< res.getStatus() << " " << res.getRedirURL());
					return res;
				}
				// If there is a definded index file search it and read it
				bool index_def = false;
				std::vector<std::string> indexs = cfg->getIndexs();
				if (!indexs.empty())
				{
					index_def = true;
					for (size_t i = 0; i < indexs.size(); ++i) {
						std::string index_file = disk_path + indexs[i];
						if (stat(index_file.c_str(), &stat_buf) != -1
							&& S_ISREG(stat_buf.st_mode)) {
							res.setDiskPath(index_file);
                            if (setCgiHandlerIfConfigured(index_file, *cfg, res)) {
                                res.setCgiScriptName(target + indexs[i]);
                                if (hasEncodedSlash(req.getPath()))
                                    res.setError(BAD_REQUEST);
                                return res;
                            }
							res.setHandler(READ_FILE);
							LOG_DEBUG("Processor: index file found -> path: "
								<< disk_path);
							return res;
						}
					}
					LOG_DEBUG("Processor: no valid index file found");
				}

				// If there is no index file tries autoindex
				if (cfg->getAutoindex()) {
					res.setHandler(LIST_DIR);
					LOG_DEBUG("Processor: autoindex is on -> LIST DIR");
					return res;
				} else {
					// If autoindex is off and there is a definde index file -> NOT FOUND
					if (index_def) {
						res.setError(NOT_FOUND);
						res.setHandler(ERROR_PAGE);
						return res;
					}
					res.setError(FORBIDDEN);
					res.setHandler(ERROR_PAGE);
					LOG_DEBUG("Processor: autoindex is off -> " << res.getStatus());
					return res;
				}
			}
			case 2: // POST
				res.setError(FORBIDDEN);
				LOG_DEBUG("Processor: POST method not valid on dirs -> " 
					<< res.getStatus());
				return res;
			case 3: // DELETE
				res.setHandler(REMOVE_FILE);
				LOG_DEBUG("Processor: DELETE method not valid on dirs -> "
					<< res.getStatus());
				return res;

			default:
				res.setError(METHOD_NOT_ALLOWED);
				LOG_DEBUG("Processor: unknown method -> "
					<< res.getStatus());
				return res;
		}
	}
	// When target is an accesible file
	else if (S_ISREG(stat_buf.st_mode)) {
		LOG_DEBUG("Processor: path corresponds to a regular file");
        if (setCgiHandlerIfConfigured(disk_path, *cfg, res)) {
			LOG_DEBUG("Processor: cgi configured, calling cgi handler"); 
            res.setCgiScriptName(target);
            if (hasEncodedSlash(req.getPath()))
                res.setError(BAD_REQUEST);
            return res;
        }
		switch (methodSwitch(req.getMethod())) {
			case 4: //HEAD
			case 1: // GET
				res.setHandler(READ_FILE);
				return res;
			case 2: // POST
				res.setHandler(WRITE_FILE);
				return res;
			case 3: // DELETE
				res.setHandler(REMOVE_FILE);
				return res;

			default:
				res.setError(METHOD_NOT_ALLOWED);
				return res;
		}
	}
	// Target is neither a directory nor a regular file (fifo, socket...)
	else
	{
		LOG_WARNING("Processor: path corresponds to a forbidden resource");
		res.setError(FORBIDDEN);
		return res;
	}
	return res;
}
