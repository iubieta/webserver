#include "../inc/Headers.hpp"
#include "../inc/log_global.hpp"
#include <cctype>
#include <iostream>

Headers::Headers():headers_(), bytes_header(0) {}

Headers::~Headers()
{
}

void Headers::normalize(std::string &key)
{
	for(size_t i = 0; i < key.size(); i++)
		key[i] = std::tolower(static_cast<unsigned char>(key[i]));
}


int Headers::addHeader(const std::string &key,const std::string &value)
{
	std::string temp_key = key;

	normalize(temp_key);

	if (headers_.count(temp_key) != 0)
	{
		return (-1);
	}
	headers_.insert(std::make_pair(temp_key, value));
	return (0);
}

bool Headers::isInvalidKeyCharacter(char c)
{
	if ((c >= 'A' && c <= 'Z')
		|| (c >= 'a' && c <= 'z')
		|| (c >= '0' && c <= '9'))
		return (false);
	if (c == '!' || c == '#' || c == '$' || c == '%'
		|| c == '&' || c == '\'' || c == '*'
		|| c == '+' || c == '-' || c == '.'
		|| c == '^' || c == '_' || c == '`'
		|| c == '|' || c == '~')
		return (false);
	return (true);
}

bool Headers::isInvalidValueCharacter(char c)
{
	unsigned char	uc;

	uc = static_cast<unsigned char>(c);
	if (uc == ' ' || uc == '\t')
		return (false);
	if (uc >= 33 && uc <= 126)
		return (false);
	if (uc >= 128)
		return (false);
	return (true);
}

bool Headers::isInvalidKey(const std::string &key)
{
	size_t	i;

	if (key.empty())
		return (true);
	i = 0;
	while (i < key.size())
	{
		if (isInvalidKeyCharacter(key[i]))
		{
			return (true);
		}
		i++;
	}
	return (false);
}

bool Headers::isInvalidValue(const std::string &value)
{
	size_t	i;

	i = 0;
	while (i < value.size())
	{
		if (isInvalidValueCharacter(value[i]))
		{
			return (true);
		}
		i++;
	}
	return (false);
}



const std::string *Headers::getHeader(const std::string &key) const
{
	std::map<std::string, std::string>::const_iterator it = headers_.find(key);

	if (it != headers_.end())
		return &(it->second);
	return NULL;
}

const std::map<std::string, std::string> &Headers::getHeaders() const
{
	return headers_;
}

size_t Headers::addBytesHeader(size_t bytes)
{
	bytes_header += bytes;
	return bytes_header;
}

size_t Headers::getBytesHeader() const
{
	return bytes_header;
}

int Headers::tokenHeader(const std::string &line)
{
	std::string key;
	std::string value;
	std::string temp;
	size_t pos;
	size_t start;

	if (line.empty())
	{
		return -1;
	}
		
	pos = line.size();
	if (pos < 2 || line[pos - 2] != '\r'
					|| line[pos - 1] != '\n')
	{
		return -1;
	}


	pos = line.find(':');
	if (pos == std::string::npos)
	{
		return -1;
	}
	
	key = line.substr(0, pos);
	temp = line.substr(pos + 1);

	start = 0;
	while (start < temp.size() && 
		(temp[start] == ' ' || temp[start] == '\t'))
		start++;
	
	pos = temp.size() - 2;
	while(pos > start && 
		(temp[pos - 1] == ' ' || temp[pos -1] == '\t'))
		pos --;
	
	value = temp.substr(start, pos - start);

	if (isInvalidKey(key))
		return (-1);
	
	if (isInvalidValue(value))
		return (-1);

	if (addHeader(key, value) == -1)
		return (-1);

	return 0;
	
}

