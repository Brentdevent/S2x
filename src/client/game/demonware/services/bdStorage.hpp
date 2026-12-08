#pragma once

namespace demonware
{
	class bdStorage final : public service
	{
	public:
		bdStorage();

	private:
		std::vector<std::pair<std::regex, std::string>> publisher_resources_;

		void map_publisher_resource(const std::string& expression, INT id);
		bool load_publisher_resource(const std::string& name, std::string& buffer);

		void listAllPublisherFiles(service_server* server, byte_buffer* buffer);
		void getPublisherFile(service_server* server, byte_buffer* buffer);
		void getPublisherFiles(service_server* server, byte_buffer* buffer);
		void uploadAndValidateFiles(service_server* server, byte_buffer* buffer) const;
		void uploadFiles(service_server* server, byte_buffer* buffer) const;
		void getFiles(service_server* server, byte_buffer* buffer) const;
		void getFile(service_server* server, byte_buffer* buffer) const;

		void uploadHubDataFiles(service_server* server, byte_buffer* buffer) const;
		void listFilesByOwner(service_server* server, byte_buffer* buffer) const;
	};
}
