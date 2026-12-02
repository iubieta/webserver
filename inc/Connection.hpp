// Connection.hpp
// ----------------------------------------------------------------------------

#ifndef CONNECTION_HPP
#define CONNECTION_HPP

#include <cstddef>
#include <string>
#include <ctime>
#include <sys/types.h>

#include "Buffer.hpp"
#include "CgiEnvironmentBuilder.hpp"
#include "CgiManager.hpp"
#include "CgiResponseParser.hpp"
#include "HttpResponse.hpp"
#include "Processor.hpp"
#include "ResponseBuilder.hpp"
#include "ServerConfig.hpp"
#include "HttpParser.hpp"
#include "Decision.hpp"
//#include "../inc/Request.hpp"

#define BUFFLEN 32768 // 32 KB

enum e_conn_state 
{
	READING_HEADERS,
	PROCESSING,
	READING_BODY,
	RESPONDING,
    WAITING_CGI,
	FINALIZAED
};

typedef CgiEnvironmentBuilder::ConnectionInfo ConnInfo;

class Connection {
private:
	// ServerCore related
	size_t				id_;
	int					fd_;
	ConnInfo			info_;
	const ServerConfig*		config_;
	CgiManager*			cgi_;

	bool				closed_;
	Buffer				read_buff_;
	Buffer				write_buff_;
	std::time_t			last_activity_;
	e_conn_state		state_;
	
 
	// Request related
	HttpParser		parser_;
	Request     	request_;
	Processor		processor_;
	Decision		decision_;
	ResponseBuilder	builder_;
	HttpResponse	response_;

	int					last_io_error_;
	bool				process_data_;
    unsigned int        cgi_redirect_count_;

    CgiManager::StartResult     startCgi();
    bool    handleCgiStartResult(CgiManager::StartResult result);
    e_status_code   getCgiErrorStatus(CgiManager::ResultStatus status) const;
    void    buildCgiErrorResponse(e_status_code status);
    bool    followCgiRedirect(const std::string& location);
	Connection(const Connection &other);
	Connection& operator=(const Connection &other);

public:
	// TODO: add ServerConfig to the constructor
	Connection(size_t id, int fd, ConnInfo info, 
		const ServerConfig* config, CgiManager* cgi);
	~Connection();

	// Status control
	int					getFd() const;
	size_t				getId() const;
	CgiManager*			getCgi() const;
	ConnInfo			getInfo() const;

	bool		isClosed() const;	// Client closed the connection
	bool		wantsWrite() const;	// There is data on the write buffer
	time_t		getLastActivity() const;
	void		disconnect();
	double		getInactiveSeconds() const;
	int			getLastIoError() const;
	void		updateLastActivity();
	bool		getProcessData() const;
	void		setProcessData(bool processData);
    bool        acceptCgiResult(const CgiManager::CgiResult& result);

	// State control
	void		setState(e_conn_state state);
	e_conn_state getState() const;
	void		advance();
	const Buffer &getReadBuffer() const;
	
	// System I/O
	ssize_t		readFromFd();
	ssize_t		writeToFd();
	
	// Read buffer
	const char	*readData(); // Used in response builder
	size_t		readSize();
	void		consume(size_t n); // Discard n bytes from read buffer
	
	// Write buffer
	void		appendToWrite(const std::string &data); // Used in response builder
	void		appendToWrite(const char *data, size_t n); // Used in response builder
};

#endif
