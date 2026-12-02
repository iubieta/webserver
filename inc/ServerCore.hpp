// ServerCore.hpp
// ----------------------------------------------------------------------------

#ifndef SERVER_CORE_HPP
#define SERVER_CORE_HPP

#include <sys/epoll.h>
#include <vector>

#include "Connection.hpp"
#include "ListeningSocket.hpp"
#include "ServerConfig.hpp"
#include "CgiManager.hpp"

#define EVENTS_MAX 100
#define TIMEOUT_EPOLL 500
# define TIMEOUT_CONNECTION 10.0

// Struct that associates a socket to its config
struct Listener {
	const ListeningSocket*	sock_;
	const ServerConfig*		cfg_;

	Listener(ListeningSocket* s, ServerConfig* c)
		: sock_(s), cfg_(c) {};
};

enum e_endpoint {
	EP_LISTENER,
	EP_CLIENT,
	EP_CGI,
};

typedef CgiManager::Channel CgiChannel;
typedef CgiManager::EventToken EventToken;

struct Endpoint {
	e_endpoint		type_;
	int				fd_;
	size_t			conn_id_;
	CgiChannel		channel_;
};
	
class ServerCore {
	private:
		int									epoll_fd_;
		std::vector<ServerConfig>			configs_;
		std::map<EventToken, Endpoint>		endpoints_;
		std::map<EventToken, Listener>		socks_;
		std::map<EventToken, Connection*>	conns_;
		CgiManager							cgi_;
		size_t								next_conn_id_;
		CgiManager::EventToken				next_event_tok_;

		ServerCore(const ServerCore &other);
		ServerCore& operator=(const ServerCore &other);
	
		int		createEvent(int fd, EventToken tok, uint32_t mask);
		int		modifyEvent(int fd, EventToken tok, uint32_t mask);
		int		deleteEvent(int fd);
	
		void	initSockets();
		void	registerListener(EventToken tok, ListeningSocket *ls, ServerConfig* cfg);
		void	registerConnection(EventToken tok, Connection *conn);
	    bool    registerCgiInterests();
	    bool    retireCgiEndpoint(EventToken token, const CgiManager::EventBinding& binding);
	    bool    retireCgiEvents();
	    bool    maintainCgi();
	    bool    collectCgiResults();
	    bool    drainCgi();
	    bool    shutdownServer();
	    Connection* findConnectionById(unsigned long connectionId) const;
		void	cleanConnection(EventToken tok);
		void	closeSockets();
		void	closeConnections();
	
	
		int		handleSocketEvent(epoll_event &event);
		int 	handleConnectionEvent(epoll_event &event);
	    void    handleCgiEvent(epoll_event &event);
		void timeConnections();
		int processConnections();
	 	void	advanceConnections();
		int		logEpollError() const;

	public:
	
	ServerCore(std::vector<ServerConfig> configs);
	~ServerCore();

	int	setup();
	int run();
};

#endif
