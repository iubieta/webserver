// Processor.cpp
// -----------------------------------------------------------------------------

#include <cerrno>
#include <cstring>
#include <string>
#include <vector>
#include <sstream>
#include <sys/stat.h>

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
	//std::string new_path = PathUtils::decodePath(req.getPath());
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

	// TODO: refactor with file utils 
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
		// if (disk_path[disk_path.size() - 1] != '/')
		// {
		// 	disk_path += "/";
		// 	res.setDiskPath(disk_path);
		// }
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
		switch (methodSwitch(req.getMethod())) 
		{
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
			// TODO: implement HEAD method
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
