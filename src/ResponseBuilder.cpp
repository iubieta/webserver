// ResponseBuilder.cpp
// -----------------------------------------------------------------------------

#include "../inc/ResponseBuilder.hpp"
#include "../inc/mime_types.hpp"
#include "../inc/log_macros.hpp"
#include <dirent.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>


// Builders --------------------------------------------------------------------
// The builder has the server configs corresponding to the connection as input
ResponseBuilder::ResponseBuilder() {}

ResponseBuilder::~ResponseBuilder() {}

// Helpers ---------------------------------------------------------------------
e_file_result ResponseBuilder::buildBody
	(const std::string& file_path, HttpResponse& res) const
{
	std::string content;
	e_file_result fr = loadFile(file_path, content);
	if (fr == FILE_OK)
	{
		res.setBody(content);
		std::string mime_type = getMimeType(getFileExtension(file_path));
		res.addHeader("Content-Type", mime_type);
	}
	return fr;
}

void ResponseBuilder::fileHandlingError
	(e_file_result error, Decision& data, HttpResponse& res) const
{
	switch (error) {
		case FILE_OK:
			return;
		case FILE_NOT_FOUND:
			data.setError(NOT_FOUND);
			return errorHandler(data, res);
		case FILE_FORBIDDEN:
			data.setError(FORBIDDEN);
			return errorHandler(data, res);
		case FILE_ERROR:
			data.setError(INTERNAL_ERROR);
			return errorHandler(data, res);
	}
}

// Reading File ----------------------------------------------------------------
void ResponseBuilder::readFile(Decision& data, HttpResponse& res) const {
	std::string file_path = data.getDiskPath();
	e_file_result fr = buildBody(file_path, res);
	if (fr != FILE_OK)
		fileHandlingError(fr, data, res);
}

// Writing file ----------------------------------------------------------------
void ResponseBuilder::writeFile(Decision& data, HttpResponse& res) const {
	std::string file_path = data.getDiskPath();

	// Write file
	bool existed = true;
	const std::string body = data.getBody();
	e_file_result fr = writeToFile(file_path, body, existed);
	if (fr != FILE_OK)
		return fileHandlingError(fr, data, res);
	
	// Set headers
	if (existed) {
		if (body.empty()){
			res.setStatusCode(NO_CONTENT);
		}
	} else {
		res.setWholeStatus(CREATED);
		res.addHeader("Location", data.getTarget());
	}
}

// Remove file -----------------------------------------------------------------
void ResponseBuilder::removeFile(Decision& data, HttpResponse& res) const {
	std::string file_path = data.getDiskPath();
	e_file_result fr = removeFileAt(file_path);
	if (fr != FILE_OK) {
		return fileHandlingError(fr, data, res);
	}
	// Set status
	res.setWholeStatus(NO_CONTENT);
}


// List directory --------------------------------------------------------------
void ResponseBuilder::listDir(Decision& data, HttpResponse &res) const
{
	std::ostringstream oss;
    oss << "<!DOCTYPE html>\n"
    << "<html>\n"
    << "<head><title> Index of " <<  data.getTarget() << "</title></head>\n"
    << "<body>\n"
    << "<h1> Index of " << data.getTarget() << "</h1>\n"
    << "<hr>\n"
    << "<ul>\n"
	<< "<li><a href=\"../\">../</a></li>";

	
	std::string dir_path = data.getDiskPath();
	DIR* dir = opendir(dir_path.c_str());
	if (!dir) {
		data.setError(INTERNAL_ERROR);
		return errorHandler(data, res);
	}

	struct dirent* ent = readdir(dir);
	while (ent != NULL) {
		std::string name = ent->d_name;
		ent = readdir(dir);
		if (name == "." || name == ".." || name[0] == '.')
			continue;

		struct stat st;
		if (stat((dir_path + name).c_str(), &st) == -1) {
			data.setError(INTERNAL_ERROR);
			closedir(dir);
			return errorHandler(data, res);
		}
		if (S_ISDIR(st.st_mode))
			name += "/";

		oss << "<li><a href=\"" << name << "\">" << name << "</a></li>\n";
	}
	closedir(dir);
    
    oss << "</ul>\n"
	<< "<p>webserver/0.1</p>\n"
    << "</body>\n"
    << "</html>\n";
	
	res.setBody(oss.str());
	res.addHeader("Content-type", getMimeType("html"));
}

// Redirection -----------------------------------------------------------------
void ResponseBuilder::redirect(const Decision& data, HttpResponse &res) const
{
	res.addHeader("Location", data.getRedirURL());
}

// Error Handler ---------------------------------------------------------------
void ResponseBuilder::errorHandler(const Decision& data, HttpResponse &res) const
{
	res.setWholeStatus(data.getStatus());

	std::string file_path = data.getErrorPage();
	LOG_DEBUG("ResponseBuilder: error page: " << file_path);
	if (buildBody(file_path, res) != FILE_OK) {
		res.setBody(buildDefaultErrorPage(res.getStatusCode()));
		res.addHeader("Content-Type", "text/html");
		if (data.getStatus() == METHOD_NOT_ALLOWED) {
			std::vector<std::string> vec = data.getLocationConfig()->getMethods();
			std::string vec_str;
			for (size_t i = 0; i < vec.size(); ++i) {
				vec_str += vec[i];
				if (i < vec.size() - 1)
					vec_str += ", ";
			}
			res.addHeader("Allow", vec_str);
		}
	}
}

std::string ResponseBuilder::buildDefaultErrorPage(e_status_code code) const
{
	std::ostringstream oss;
	std::string msg = getStatusMessage(code);

    oss << "<!DOCTYPE html>\n"
    << "<html>\n"
    << "<head><title>" << code << " " << msg << "</title></head>\n"
    << "<body>\n"
    << "<h1>" << code << " " << msg << "</h1>\n"
    << "<hr>\n"
    << "<p>webserver/0.1</p>\n"
    << "</body>\n"
    << "</html>\n";

    return oss.str();
}


// Public methods --------------------------------------------------------------

HttpResponse ResponseBuilder::execute(Decision& data) const {
	HttpResponse res;
	res.setVersion(HTTP_V1_1);
	res.setWholeStatus(data.getStatus());
	switch (data.getHandler()) {
		case READ_FILE:
			LOG_DEBUG("Builder: reading file");
			readFile(data, res);
			break;
		case WRITE_FILE:
			LOG_DEBUG("Builder: writing file");
			readFile(data, res);
			writeFile(data, res);
			break;
		case REMOVE_FILE:
			LOG_DEBUG("Builder: removing file");
			removeFile(data, res);
			break;
		case LIST_DIR:
			LOG_DEBUG("Builder: listing directory");
			listDir(data, res);
			break;
		case REDIRECTION:
			LOG_DEBUG("Builder: redirecting");
			redirect(data, res);
			break;
		case ERROR_PAGE:
			LOG_DEBUG("Builder: searching error page");
			errorHandler(data, res);
			break;
		default:
			LOG_DEBUG("Builder: no handler found");
			break;
	}
	return res;
}
