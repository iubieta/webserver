// Connection.cpp
// ----------------------------------------------------------------------------

#include "../inc/Connection.hpp"
#include "../inc/log_macros.hpp"
#include "../inc/OriginForm.hpp"
#include <string>
#include <vector>
#include <map>
#include <sys/socket.h>
#include <unistd.h>
#include <sstream>
#include <cerrno>

// Constructors ---------------------------------------------------------------
Connection::Connection(
		size_t id,
		int fd, 
		CgiEnvironmentBuilder::ConnectionInfo info, 
		const ServerConfig* config,
		CgiManager *cgi
	) : 
	id_(id), fd_(fd), info_(info), config_(config), cgi_(cgi),
	closed_(false), last_activity_(time(NULL)), state_(READING_HEADERS), 
	parser_(), request_(), processor_(config), decision_(), response_(),
	last_io_error_(0), process_data_(false), cgi_redirect_count_(0)
{
	std::ostringstream msg;
	msg << "Connection: obj created (fd: " << fd_ << ")"; 
	ft_log::global().debug(msg.str(), __FILE__, __LINE__);
}

Connection::~Connection() {
	LOG_DEBUG("Connection: destructor called");
	if (fd_ != -1) {
		close(fd_);
		LOG_DEBUG("Connection: closing fd: " << fd_);
	}
}

// Private methods
// Request CGI execution using the current connection data.
CgiManager::StartResult Connection::startCgi()
{
    if (cgi_ == NULL)
        return CgiManager::CGI_START_INVALID;
    return cgi_->start(id_, request_, decision_, info_);
}

// Translate the CGI start result into a connection decision.
bool Connection::handleCgiStartResult(CgiManager::StartResult result)
{
    if (result == CgiManager::CGI_START_STARTED)
        return true;

    LOG_WARNING("Connection: CGI start failed -> id: "
        << id_ << " result: " << result);

    if (result == CgiManager::CGI_START_MEMORY_ERROR
        || result == CgiManager::CGI_START_SHUTTING_DOWN)
        decision_.setError(SERVICE_UNAVAILABLE);
    else
        decision_.setError(INTERNAL_ERROR);
    return false;
}

// Translate a failed CGI execution into an HTTP status code.
e_status_code Connection::getCgiErrorStatus(CgiManager::ResultStatus status) const
{
    switch (status)
    {
        case CgiManager::CGI_RESULT_TIMEOUT:
            return GATEWAY_TIMEOUT;

        case CgiManager::CGI_RESULT_OUTPUT_LIMIT:
            return BAD_GATEWAY;

        case CgiManager::CGI_RESULT_GLOBAL_LIMIT:
        case CgiManager::CGI_RESULT_MEMORY_ERROR:
            return SERVICE_UNAVAILABLE;

        default:
            return INTERNAL_ERROR;
    }
}

// Build an HTTP error response for a failed CGI request.
void Connection::buildCgiErrorResponse(e_status_code status)
{
    decision_.setError(status);
    response_ = builder_.execute(decision_);

    std::string response = response_.build();

    // HEAD responses must not contain a message body.
    if (request_.getMethod() == "HEAD")
    {
        std::string::size_type pos = response.find("\r\n\r\n");

        if (pos != std::string::npos)
            response.erase(pos + 4);
    }

    write_buff_.append(response);
    state_ = FINALIZAED;
    process_data_ = true;
}

// Reprocess a local CGI redirect as an internal request.
bool Connection::followCgiRedirect(const std::string& location)
{
    OriginForm target;
    std::vector<std::string> tokens;
    std::map<std::string, std::string> headers;

    // Prevent infinite internal redirection loops.
    if (cgi_redirect_count_ >= 5)
    {
        LOG_WARNING("Connection: CGI redirect limit reached -> id: " << id_);
        return false;
    }

    // Validate the new request target.
    if (location.size() > MAX_REQUEST_LINE_SIZE)
        return false;

    const std::string method = request_.getMethod() == "HEAD" ? "HEAD" : "GET";

    tokens.push_back(method);
    tokens.push_back(location);
    tokens.push_back(HTTP_V1_1);

    if (target.requestLine(tokens) != 0)
        return false;

    // Remove headers associated with the original request body.
    headers = request_.getHeaders();
    headers.erase("content-length");
    headers.erase("content-type");
    headers.erase("transfer-encoding");
    headers.erase("content-encoding");
    headers.erase("expect");
    headers.erase("trailer");

    // Prepare the redirected request.
    ++cgi_redirect_count_;

    request_.setRequest(location);
    request_.setPath(target.getPath());
    request_.setQuery(target.getQuery());
    request_.setMethod(method);
    request_.setBody("");
    request_.setHeaders(headers);
    request_.setStatus(OK);

    // Resolve the new resource using the normal request processor.
    decision_ = processor_.procRequest(request_);

    state_ = RESPONDING;
    process_data_ = true;

    LOG_DEBUG("Connection: following local CGI redirect ->"
        << " id: " << id_
        << " location: " << location
        << " count: " << cgi_redirect_count_);

    return true;
}

// Public methods -------------------------------------------------------------

// Status control
size_t Connection::getId() const {
	return id_;
}

int Connection::getFd() const {
	return fd_;
}

CgiManager* Connection::getCgi() const {
	return cgi_;
}

CgiEnvironmentBuilder::ConnectionInfo Connection::getInfo() const {
	return info_;
}

bool Connection::isClosed() const {
	return closed_;
}

bool Connection::wantsWrite() const {
	return !write_buff_.empty();
}

time_t Connection::getLastActivity() const {
	return last_activity_;
}

const Buffer &Connection::getReadBuffer() const
{
	return read_buff_;
}

void Connection::updateLastActivity()
{
	std::stringstream ss;
	last_activity_ = std::time(NULL);
	LOG_DEBUG("Connection: updated last activity time: " << last_activity_);
}

int Connection::getLastIoError() const
{
	return last_io_error_;
}

double Connection::getInactiveSeconds() const
{
	std::time_t	now;
	double	eleapsed;

	now = std::time(NULL);
	eleapsed = std::difftime(now, last_activity_);
	return eleapsed;
}

void Connection::disconnect() {
	if (fd_ != -1) {
		LOG_DEBUG("Connection: closing fd: " << fd_);
		close(fd_);
		fd_ = -1;
	}
	closed_ = true;
}


bool Connection::getProcessData() const
{
	return process_data_;
}

void Connection::setProcessData(bool processData)
{
	process_data_ = processData;
}

// System I/0
ssize_t Connection::readFromFd() 
{
	char	temp[BUFFLEN];
	ssize_t read_bytes;

	last_io_error_ = 0;

	if (fd_ == -1) 
	{
		LOG_WARNING("Connection: imposible to read, no open fd");
		last_io_error_ = EBADF;
		return -1;
	}

	read_bytes = recv(fd_, temp, BUFFLEN, 0);
	LOG_DEBUG("Connection " << read_bytes << " bytes read");
	if (read_bytes < 0)
	{
		LOG_WARNING("Connection: receiving failed");
	}
	
	// Client disconnection
	if (read_bytes == 0)
	{
		LOG_WARNING("Connection: peer socket shutdown");
	}

	// Normal receive
	if (read_bytes > 0) 
	{
		read_buff_.append(temp, read_bytes);
		LOG_DEBUG("Connection: bytes appended to read buffer");
		process_data_ = true;
		updateLastActivity();
	}

	return read_bytes;
}

ssize_t Connection::writeToFd()
{
	const char	*data;
	size_t		write_len;
	ssize_t		sent_bytes;

	last_io_error_ = 0;

	if (fd_ == -1)
	{
		last_io_error_ = EBADF;
		LOG_WARNING("Connection: imposible to write, no open fd");
		return -1;
	}

	if (write_buff_.empty()) {
		LOG_WARNING("Connection: imposible to write, buffer empty");
		return 0;
	}

	data = write_buff_.data();
	write_len = write_buff_.size();
	if (write_len > BUFFLEN)
		write_len = BUFFLEN;

	sent_bytes = send(fd_, data, write_len, MSG_NOSIGNAL);
	LOG_DEBUG("Connection: " << sent_bytes << " bytes sent");

	if (sent_bytes < 0)
	{
		LOG_WARNING("Connection: sending failed");
		return sent_bytes;
	}

	if (sent_bytes == 0)
	{
		LOG_WARNING("Connection: send made no progress");
	}

	if (sent_bytes > 0) {
		write_buff_.consume(sent_bytes);
		LOG_DEBUG("Connection: bytes consumed from write buffer");
	}

	return sent_bytes;
}

// Read buffer
const char *Connection::readData() {
	return read_buff_.data();
}

size_t	Connection::readSize() {
	return read_buff_.size();
}

void Connection::consume(size_t n) {
	read_buff_.consume(n);
}

// Write buffer
void Connection::appendToWrite(const std::string &data) {
	write_buff_.append(data);
}

void Connection::appendToWrite(const char *data, size_t n) {
	write_buff_.append(data, n);
}

e_conn_state Connection::getState() const {
	return state_;
}

void	Connection::advance() 
{
	e_parser_state	parser_state;
	size_t client_max_body = 0;
	
	switch (state_) 
	{
		case READING_HEADERS:
		{
			parser_state = parser_.stateHandler(read_buff_, request_);
			if (parser_state == BODY 
				|| parser_state == COMPLETE 
				|| parser_state == ERROR)
			{
				LOG_DEBUG("Connection: request received -> fd: " << fd_);
				LOG_INFO("--- REQUEST: "
					<< request_.getMethod() << " "
					<< request_.getPath() << " "
					<< request_.getQuery() << " "
					<< request_.getVersion() << " "
					<< "---"
				);
				LOG_INFO("--- HEADERS: ");
				std::map<std::string, std::string> heads(request_.getHeaders());
				std::map<std::string, std::string>::iterator it = heads.begin();
				std::map<std::string, std::string>::iterator ite = heads.end();
				for (; it != ite; ++it) {
					LOG_INFO("--- " << it->first << ": " << it->second);
				}
				state_ = PROCESSING;
				LOG_DEBUG("Connection: switched to PROCESSING state");
			}
			break;
		}
		case PROCESSING:
		{
	 		decision_ = processor_.procRequest(request_);
			LOG_DEBUG("Connection: decision took");

			if (decision_.getStatus() == OK && parser_.getState() == BODY)
			{
				if (decision_.getLocationConfig() != NULL)
					client_max_body = decision_.getLocationConfig()->getClientMax();
				if (client_max_body > 0)
					parser_.setMaxbodySize(client_max_body);
				state_ = READING_BODY;
				LOG_DEBUG("Connection: switched to READING_BODY state");
			}
			else
			{
				state_ = RESPONDING;
				LOG_DEBUG("Connection: switched to RESPONDING state");
			}
			break;
		}
		case READING_BODY:
		{
			parser_state = parser_.bodyParser(read_buff_, request_);
			if (parser_state == COMPLETE) 
			{
				decision_.setBody(request_.getBody());
				state_ = RESPONDING;
				LOG_DEBUG("Connection: switched to RESPONDING state");
			}
			else if (parser_state == ERROR) {
				state_ = PROCESSING;
				LOG_DEBUG("Connection: switched to PROCESSING state");
			}
			break;
		}
		case RESPONDING:
		{
            // Detect valid CGI requests before building the HTTP response.
            if (decision_.getHandler() == CGI && decision_.getStatus() == OK)
            {
                LOG_DEBUG("Connection: CGI request detected -> id: " << id_);
#ifdef CGI_INTEGRATION_ENABLED
                CgiManager::StartResult result = startCgi();

                if (handleCgiStartResult(result))
                {
                    state_ = WAITING_CGI;
                    LOG_DEBUG("Connection: switched to WAITING_CGI state");
                    break;
                }
#endif
            }
			response_ = builder_.execute(decision_);
			LOG_DEBUG("Connection: response generated");
			LOG_INFO("--- RESPONSE: "
				<< response_.getVersion() << " "
				<< response_.getStatusCode() << " "
				<< response_.getReasonPhrase() << " "
				<< "---"
			);
			LOG_INFO("--- HEADERS: ");
			std::map<std::string, std::string> heads(response_.getHeaders());
			std::map<std::string, std::string>::iterator it = heads.begin();
			std::map<std::string, std::string>::iterator ite = heads.end();
			for (; it != ite; ++it) {
				LOG_INFO("--- " << it->first << ": " << it->second);
			}
			LOG_INFO("--- BODY: ");
			LOG_INFO("--- " << response_.getBody());
			response_.setIsHead(request_.getMethod() == "HEAD");
			write_buff_.append(response_.build());
			state_ = FINALIZAED;
			LOG_DEBUG("Connection: switch to process ending");
			break;
		}
        case WAITING_CGI:
        {
            // Wait for the CGI result without advancing the connection.
            break;
        }
		case FINALIZAED: 
		{
			LOG_DEBUG("Connection: response generated");
			LOG_INFO("--- RESPONSE: "
				<< response_.getVersion() << " "
				<< response_.getStatusCode() << " "
				<< response_.getReasonPhrase() << " "
				<< "---"
			);
			LOG_INFO("--- HEADERS: ");
			std::map<std::string, std::string> heads(response_.getHeaders());
			std::map<std::string, std::string>::iterator it = heads.begin();
			std::map<std::string, std::string>::iterator ite = heads.end();
			for (; it != ite; ++it) {
				LOG_INFO("--- " << it->first << ": " << it->second);
			}
			LOG_INFO("--- BODY: ");
			LOG_INFO("--- " << response_.getBody());
			response_.setIsHead(request_.getMethod() == "HEAD");
			break;
		}
		
	}
}

// Accept and process a completed CGI result.
bool Connection::acceptCgiResult(const CgiManager::CgiResult& result)
{
    CgiResponseParser parser;
    CgiResponse cgi;

    // Reject results that do not belong to this connection.
    if (result.connectionId != id_ || state_ != WAITING_CGI || closed_)
        return false;

    LOG_DEBUG("Connection: CGI result received ->"
        << " id: " << id_
        << " status: " << result.status
        << " output bytes: " << result.output.size());

    // Handle failed CGI executions.
    if (result.status != CgiManager::CGI_RESULT_SUCCESS)
    {
        buildCgiErrorResponse(getCgiErrorStatus(result.status));
        return true;
    }

    // Validate and interpret the raw CGI output.
    if (parser.parse(result.output, cgi) != CgiResponseParser::OK)
    {
        LOG_WARNING("Connection: invalid CGI response -> id: " << id_);
        buildCgiErrorResponse(BAD_GATEWAY);
        return true;
    }

    // Local redirects require internal request processing.
    if (cgi.type == CgiResponse::LOCAL_REDIRECT)
    {
        if (!followCgiRedirect(cgi.location))
            buildCgiErrorResponse(BAD_GATEWAY);
        return true;
    }

    // Keep the connection response in sync with the validated CGI result.
    response_.applyCgi(cgi);

    // Serialize the validated CGI response.
	LOG_INFO("CGI RESPONSE: " << response_.buildCgi(cgi, request_.getMethod() == "HEAD"));
    write_buff_.append(response_.buildCgi(cgi, request_.getMethod() == "HEAD"));

    state_ = FINALIZAED;
    process_data_ = true;

    LOG_DEBUG("Connection: CGI response prepared ->"
        << " id: " << id_
        << " status: " << cgi.status);

    return true;
}
