/*
 * BackupContainerGoogleCloudStorage.actor.cpp
 *
 * This source file is part of the FoundationDB open source project
 *
 * Copyright 2013-2024 Apple Inc. and the FoundationDB project authors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "fdbclient/BackupContainerGoogleCloudStorage.h"
#include "fdbrpc/AsyncFileEncrypted.h"
#include <future>

#include "flow/actorcompiler.h" // This must be the last #include.

namespace {

void printGCSError(std::string const& operationName, google::cloud::Status const& status) {
	printf("(%s) : Error from GCS SDK : %s : %s\n",
	       operationName.c_str(),
	       google::cloud::StatusCodeToString(status.code()).c_str(),
	       status.message().c_str());
}

template <class T>
T waitGCSFuture(std::future<google::cloud::StatusOr<T>>&& f, std::string const& operationName) {
	auto result = f.get();
	if (result) {
		return std::move(*result);
	} else {
		printGCSError(operationName, result.status());
		throw backup_error();
	}
}

} // namespace

class BackupContainerGoogleCloudStorageImpl {
public:
	using GCSClient = google::cloud::storage::Client;

	class ReadFile final : public IAsyncFile, ReferenceCounted<ReadFile> {
		AsyncTaskThread* asyncTaskThread;
		std::string bucketName;
		std::string objectName;
		std::shared_ptr<GCSClient> client;

	public:
		virtual StringRef getClassName() override { return "BackupContainerGoogleCloudStorageImpl::ReadFile"_sr; }

		ReadFile(AsyncTaskThread& asyncTaskThread,
		         const std::string& bucketName,
		         const std::string& objectName,
		         std::shared_ptr<GCSClient> const& client)
		  : asyncTaskThread(&asyncTaskThread), bucketName(bucketName), objectName(objectName), client(client) {}

		void addref() override { ReferenceCounted<ReadFile>::addref(); }
		void delref() override { ReferenceCounted<ReadFile>::delref(); }
		Future<int> read(void* data, int length, int64_t offset) override {
			TraceEvent(SevDebug, "BCGoogleCloudStorageRead")
			    .detail("Length", length)
			    .detail("Offset", offset)
			    .detail("BucketName", bucketName)
			    .detail("ObjectName", objectName);
			return asyncTaskThread->execAsync([client = this->client,
			                                   bucketName = this->bucketName,
			                                   objectName = this->objectName,
			                                   data,
			                                   length,
			                                   offset] {
				auto reader = client->ReadObject(bucketName, objectName);
				if (!reader) {
					printGCSError("ReadObject", reader.status());
					throw backup_error();
				}
				reader.seekg(offset);
				reader.read(static_cast<char*>(data), length);
				return static_cast<int>(reader.gcount());
			});
		}
		Future<Void> zeroRange(int64_t offset, int64_t length) override { throw file_not_writable(); }
		Future<Void> write(void const* data, int length, int64_t offset) override { throw file_not_writable(); }
		Future<Void> truncate(int64_t size) override { throw file_not_writable(); }
		Future<Void> sync() override { throw file_not_writable(); }
		Future<int64_t> size() const override {
			TraceEvent(SevDebug, "BCGoogleCloudStorageReadFileSize")
			    .detail("BucketName", bucketName)
			    .detail("ObjectName", objectName);
			return asyncTaskThread->execAsync(
			    [client = this->client, bucketName = this->bucketName, objectName = this->objectName] {
				    auto metadata = client->GetObjectMetadata(bucketName, objectName);
				    if (!metadata) {
					    printGCSError("GetObjectMetadata", metadata.status());
					    throw backup_error();
				    }
				    return static_cast<int64_t>(metadata->size());
			    });
		}
		std::string getFilename() const override { return objectName; }
		int64_t debugFD() const override { return 0; }
	};

	class WriteFile final : public IAsyncFile, ReferenceCounted<WriteFile> {
		AsyncTaskThread* asyncTaskThread;
		std::string bucketName;
		std::string objectName;
		std::shared_ptr<GCSClient> client;
		int64_t m_cursor{ 0 };
		std::string buffer;

		static constexpr size_t bufferLimit = 1 << 20; // 1MB buffer

	public:
		virtual StringRef getClassName() override { return "BackupContainerGoogleCloudStorageImpl::WriteFile"_sr; }

		WriteFile(AsyncTaskThread& asyncTaskThread,
		          const std::string& bucketName,
		          const std::string& objectName,
		          std::shared_ptr<GCSClient> const& client)
		  : asyncTaskThread(&asyncTaskThread), bucketName(bucketName), objectName(objectName), client(client) {}

		void addref() override { ReferenceCounted<WriteFile>::addref(); }
		void delref() override { ReferenceCounted<WriteFile>::delref(); }
		Future<int> read(void* data, int length, int64_t offset) override { throw file_not_readable(); }
		Future<Void> write(void const* data, int length, int64_t offset) override {
			if (offset != m_cursor) {
				throw non_sequential_op();
			}
			m_cursor += length;
			auto p = static_cast<char const*>(data);
			buffer.append(p, length);
			if (buffer.size() > bufferLimit) {
				return sync();
			} else {
				return Void();
			}
		}
		Future<Void> truncate(int64_t size) override {
			if (size != m_cursor) {
				throw non_sequential_op();
			}
			return Void();
		}
		Future<Void> sync() override {
			TraceEvent(SevDebug, "BCGoogleCloudStorageSync")
			    .detail("Length", buffer.size())
			    .detail("BucketName", bucketName)
			    .detail("ObjectName", objectName);
			auto movedBuffer = std::move(buffer);
			buffer = {};
			if (!movedBuffer.empty()) {
				return asyncTaskThread->execAsync([client = this->client,
				                                   bucketName = this->bucketName,
				                                   objectName = this->objectName,
				                                   buffer = std::move(movedBuffer)] {
					auto writer = client->WriteObject(bucketName, objectName);
					writer.write(buffer.data(), buffer.size());
					writer.Close();
					if (!writer.metadata()) {
						printGCSError("WriteObject", writer.metadata().status());
						throw backup_error();
					}
					return Void();
				});
			}
			return Void();
		}
		Future<int64_t> size() const override {
			TraceEvent(SevDebug, "BCGoogleCloudStorageSize")
			    .detail("BucketName", bucketName)
			    .detail("ObjectName", objectName);
			return asyncTaskThread->execAsync(
			    [client = this->client, bucketName = this->bucketName, objectName = this->objectName] {
				    auto metadata = client->GetObjectMetadata(bucketName, objectName);
				    if (!metadata) {
					    printGCSError("GetObjectMetadata", metadata.status());
					    throw backup_error();
				    }
				    return static_cast<int64_t>(metadata->size());
			    });
		}
		std::string getFilename() const override { return objectName; }
		int64_t debugFD() const override { return -1; }
	};

	class BackupFile final : public IBackupFile, ReferenceCounted<BackupFile> {
		Reference<IAsyncFile> m_file;
		int64_t m_offset;

	public:
		BackupFile(const std::string& fileName, Reference<IAsyncFile> file)
		  : IBackupFile(fileName), m_file(file), m_offset(0) {}
		Future<Void> append(const void* data, int len) override {
			Future<Void> r = m_file->write(data, len, m_offset);
			m_offset += len;
			return r;
		}
		Future<Void> finish() override {
			Reference<BackupFile> self = Reference<BackupFile>::addRef(this);
			return map(m_file->sync(), [=](Void _) {
				self->m_file.clear();
				return Void();
			});
		}
		int64_t size() const override { return m_offset; }
		void addref() override { ReferenceCounted<BackupFile>::addref(); }
		void delref() override { ReferenceCounted<BackupFile>::delref(); }
	};

	// Hack to get around the fact that macros don't work inside actor functions
	static Reference<IAsyncFile> encryptFile(Reference<IAsyncFile> const& f, AsyncFileEncrypted::Mode mode) {
		Reference<IAsyncFile> result = f;
		result = makeReference<AsyncFileEncrypted>(result, mode);
		return result;
	}

	ACTOR static Future<Reference<IAsyncFile>> readFile(BackupContainerGoogleCloudStorage* self, std::string fileName) {
		bool exists = wait(self->objectExists(fileName));
		if (!exists) {
			throw file_not_found();
		}
		std::string objectName = self->getObjectName(fileName);
		Reference<IAsyncFile> f =
		    makeReference<ReadFile>(self->asyncTaskThread, self->bucketName, objectName, self->client);
		// Skip encryption for properties/ folder
		if (self->usesEncryption() && !StringRef(fileName).startsWith("properties/"_sr)) {
			f = encryptFile(f, AsyncFileEncrypted::Mode::READ_ONLY);
		}
		return f;
	}

	ACTOR static Future<Reference<IBackupFile>> writeFile(BackupContainerGoogleCloudStorage* self, std::string fileName) {
		TraceEvent(SevDebug, "BCGoogleCloudStorageCreateWriteFile")
		    .detail("BucketName", self->bucketName)
		    .detail("FileName", fileName);
		std::string objectName = self->getObjectName(fileName);
		Reference<IAsyncFile> f =
		    makeReference<WriteFile>(self->asyncTaskThread, self->bucketName, objectName, self->client);
		// Skip encryption for properties/ folder
		if (self->usesEncryption() && !StringRef(fileName).startsWith("properties/"_sr)) {
			f = encryptFile(f, AsyncFileEncrypted::Mode::APPEND_ONLY);
		}
		return makeReference<BackupFile>(fileName, f);
	}

	static void listObjects(std::shared_ptr<GCSClient> const& client,
	                       const std::string& bucketName,
	                       const std::string& prefix,
	                       std::function<bool(std::string const&)> folderPathFilter,
	                       BackupContainerFileSystem::FilesAndSizesT& result) {
		auto objects = client->ListObjects(bucketName, google::cloud::storage::Prefix(prefix));
		for (auto const& object : objects) {
			if (!object) {
				printGCSError("ListObjects", object.status());
				throw backup_error();
			}
			std::string name = object->name();
			// Remove prefix from object name to get relative path
			if (name.size() > prefix.size() && name.substr(0, prefix.size()) == prefix) {
				name = name.substr(prefix.size());
			}
			// Check if this is a directory-like object or should be filtered
			if ((name.empty() || name.back() == '/') && (!folderPathFilter || folderPathFilter(name))) {
				// For directories, recursively list
				if (!name.empty()) {
					listObjects(client, bucketName, prefix + name, folderPathFilter, result);
				}
			} else if (!name.empty() && name.back() != '/') {
				result.emplace_back(name, object->size());
			}
		}
	}

	ACTOR static Future<Void> deleteContainer(BackupContainerGoogleCloudStorage* self, int* pNumDeleted) {
		state int filesToDelete = 0;
		if (pNumDeleted) {
			BackupContainerFileSystem::FilesAndSizesT files = wait(self->listFiles());
			filesToDelete = files.size();
		}
		TraceEvent(SevDebug, "BCGoogleCloudStorageDeleteContainer")
		    .detail("FilesToDelete", filesToDelete)
		    .detail("BucketName", self->bucketName)
		    .detail("Prefix", self->prefix)
		    .detail("TrackNumDeleted", pNumDeleted != nullptr);
		
		// Delete all objects with the prefix
		wait(self->asyncTaskThread.execAsync([bucketName = self->bucketName, prefix = self->prefix, client = self->client] {
			auto objects = client->ListObjects(bucketName, google::cloud::storage::Prefix(prefix));
			for (auto const& object : objects) {
				if (!object) {
					printGCSError("ListObjects", object.status());
					throw backup_error();
				}
				auto result = client->DeleteObject(bucketName, object->name());
				if (!result.ok() && result.code() != google::cloud::StatusCode::kNotFound) {
					printGCSError("DeleteObject", result);
					throw backup_error();
				}
			}
			return Void();
		}));
		
		if (pNumDeleted) {
			*pNumDeleted += filesToDelete;
		}
		return Void();
	}
};

Future<bool> BackupContainerGoogleCloudStorage::objectExists(const std::string& fileName) {
	TraceEvent(SevDebug, "BCGoogleCloudStorageCheckExists")
	    .detail("FileName", fileName)
	    .detail("BucketName", bucketName);
	std::string objectName = getObjectName(fileName);
	return asyncTaskThread.execAsync([client = this->client, bucketName = this->bucketName, objectName = objectName] {
		auto metadata = client->GetObjectMetadata(bucketName, objectName);
		if (metadata) {
			return true;
		} else {
			if (metadata.status().code() == google::cloud::StatusCode::kNotFound) {
				return false;
			} else {
				printGCSError("GetObjectMetadata", metadata.status());
				throw backup_error();
			}
		}
	});
}

BackupContainerGoogleCloudStorage::BackupContainerGoogleCloudStorage(const std::string& bucketName,
                                                                     const std::string& prefix,
                                                                     const Optional<std::string>& encryptionKeyFileName)
  : bucketName(bucketName), prefix(prefix) {
	setEncryptionKey(encryptionKeyFileName);
	
	// Initialize GCS client with default credentials
	client = std::make_shared<google::cloud::storage::Client>();
}

void BackupContainerGoogleCloudStorage::addref() {
	return ReferenceCounted<BackupContainerGoogleCloudStorage>::addref();
}
void BackupContainerGoogleCloudStorage::delref() {
	return ReferenceCounted<BackupContainerGoogleCloudStorage>::delref();
}

Future<Void> BackupContainerGoogleCloudStorage::create() {
	TraceEvent(SevDebug, "BCGoogleCloudStorageCreateContainer").detail("BucketName", bucketName);
	Future<Void> createBucketFuture =
	    asyncTaskThread.execAsync([bucketName = this->bucketName, client = this->client] {
		    auto metadata = client->GetBucketMetadata(bucketName);
		    if (!metadata) {
			    if (metadata.status().code() == google::cloud::StatusCode::kNotFound) {
				    // Try to create the bucket
				    auto created = client->CreateBucket(bucketName, google::cloud::storage::BucketMetadata{});
				    if (!created) {
					    printGCSError("CreateBucket", created.status());
					    throw backup_error();
				    }
			    } else {
				    printGCSError("GetBucketMetadata", metadata.status());
				    throw backup_error();
			    }
		    }
		    return Void();
	    });
	Future<Void> encryptionSetupFuture = usesEncryption() ? encryptionSetupComplete() : Void();
	return createBucketFuture && encryptionSetupFuture;
}

Future<bool> BackupContainerGoogleCloudStorage::exists() {
	TraceEvent(SevDebug, "BCGoogleCloudStorageCheckContainerExists").detail("BucketName", bucketName);
	return asyncTaskThread.execAsync([bucketName = this->bucketName, client = this->client] {
		auto metadata = client->GetBucketMetadata(bucketName);
		if (metadata) {
			return true;
		} else {
			if (metadata.status().code() == google::cloud::StatusCode::kNotFound) {
				return false;
			} else {
				printGCSError("GetBucketMetadata", metadata.status());
				throw backup_error();
			}
		}
	});
}

Future<Reference<IAsyncFile>> BackupContainerGoogleCloudStorage::readFile(const std::string& fileName) {
	return BackupContainerGoogleCloudStorageImpl::readFile(this, fileName);
}

Future<Reference<IBackupFile>> BackupContainerGoogleCloudStorage::writeFile(const std::string& fileName) {
	return BackupContainerGoogleCloudStorageImpl::writeFile(this, fileName);
}

Future<Void> BackupContainerGoogleCloudStorage::writeEntireFile(const std::string& fileName,
                                                               const std::string& fileContents) {
	return writeEntireFileFallback(fileName, fileContents);
}

Future<BackupContainerFileSystem::FilesAndSizesT> BackupContainerGoogleCloudStorage::listFiles(
    const std::string& path,
    std::function<bool(std::string const&)> folderPathFilter) {
	TraceEvent(SevDebug, "BCGoogleCloudStorageListFiles").detail("BucketName", bucketName).detail("Path", path);
	return asyncTaskThread.execAsync(
	    [client = this->client, bucketName = this->bucketName, prefix = this->prefix + path, folderPathFilter = folderPathFilter] {
		    FilesAndSizesT result;
		    BackupContainerGoogleCloudStorageImpl::listObjects(client, bucketName, prefix, folderPathFilter, result);
		    return result;
	    });
}

Future<Void> BackupContainerGoogleCloudStorage::deleteFile(const std::string& fileName) {
	TraceEvent(SevDebug, "BCGoogleCloudStorageDeleteFile")
	    .detail("BucketName", bucketName)
	    .detail("FileName", fileName);
	std::string objectName = getObjectName(fileName);
	return asyncTaskThread.execAsync([bucketName = this->bucketName, objectName = objectName, client = client]() {
		auto result = client->DeleteObject(bucketName, objectName);
		if (!result.ok() && result.code() != google::cloud::StatusCode::kNotFound) {
			printGCSError("DeleteObject", result);
			throw backup_error();
		}
		return Void();
	});
}

Future<Void> BackupContainerGoogleCloudStorage::deleteContainer(int* pNumDeleted) {
	return BackupContainerGoogleCloudStorageImpl::deleteContainer(this, pNumDeleted);
}

Future<std::vector<std::string>> BackupContainerGoogleCloudStorage::listURLs(const std::string& baseURL) {
	// TODO: Implement this to list available buckets
	return std::vector<std::string>{};
}

std::string BackupContainerGoogleCloudStorage::getURLFormat() {
	return "gcs://<bucket>/<prefix>/";
}

std::string BackupContainerGoogleCloudStorage::getObjectName(const std::string& fileName) const {
	return prefix + fileName;
}
