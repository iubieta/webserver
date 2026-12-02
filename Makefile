# Makefile
# -----------------------------------------------------------------------------

NAME	:= webserv

CXX 		:= c++
CXXFLAGS 	:= -Wall -Wextra -Werror -std=c++98 -g
CPPFLAGS	:= -I inc -MMD -MP

SRC_DIR		:= src
OBJ_DIR		:= obj

SRCS	:= 	main.cpp ServerCore.cpp \
			Logger.cpp log_global.cpp \
			ConfigParser.cpp LocationConfig.cpp ServerConfig.cpp \
			ListeningSocket.cpp Buffer.cpp Connection.cpp HttpParser.cpp \
			Request.cpp RequestLine.cpp OriginForm.cpp Headers.cpp AbsoluteForm.cpp \
			HttpResponse.cpp Decision.cpp http_status_codes.cpp \
			mime_types.cpp file_utils.cpp ResponseBuilder.cpp \
			path_utils.cpp Processor.cpp signal.cpp \
			CgiEnvironmentBuilder.cpp CgiExecArguments.cpp CgiLaunchData.cpp \
			CgiManager.cpp CgiProcess.cpp CgiResponseParser.cpp

OBJS	:= $(SRCS:%.cpp=$(OBJ_DIR)/%.o)
DEPS	:= $(OBJS:.o=.d)

LIB_OBJS	:= $(filter-out $(OBJ_DIR)/main.o, $(OBJS))

all: $(NAME)

$(NAME): $(OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.cpp | $(OBJ_DIR)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -c $< -o $@

$(OBJ_DIR):
	mkdir -p $@

clean:
	rm -rf $(OBJ_DIR)

fclean: clean
	rm -f $(NAME)

re:
	$(MAKE) fclean
	$(MAKE) all

.PHONY: all clean fclean re test
