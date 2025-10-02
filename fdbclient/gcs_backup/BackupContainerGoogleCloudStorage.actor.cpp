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
#include <sstream>

#include "google/cloud/storage/client.h"

#include "flow/actorcompiler.h" // This must be the last #include.

namespace gcs = ::google::cloud::storage;

namespace {

void printGCSError(std::string const& operationName, google::cloud::Status const& status) {
	TraceEvent(SevWarn, "GCSError")
	    .detail("Operation", operationName)
	    .detail("Code", status.code())
	    .detail("Message", status.message());
}

template <class T>
T waitGCSFuture(std::future<google::cloud::StatusOr<T>>&& f, std::string const& operationName) {
	auto statusOr = f.get();
	if (statusOr.ok()) {
		return std::move(*statusOr);
	} else {
		printGCSError(operationName, statusOr.status());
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
			TraceEvent(SevDebug, "BCGCSRead")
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
				auto reader = client->ReadObject(bucketName, objectName, gcs::ReadRange(offset, offset + length));
				if (!reader.status().ok()) {
					printGCSError("ReadObject", reader.status());
					throw backup_error();
				}
				std::string contents((std::istreambuf_iterator<char>(reader)), std::istreambuf_iterator<char>());
				memcpy(data, contents.data(), contents.size());
				return static_cast<int>(contents.size());
			});
		}

		Future<Void> zeroRange(int64_t offset, int64_t length) override { throw file_not_writable(); }
		Future<Void> write(void const* data, int length, int64_t offset) override { throw file_not_writable(); }
		Future<Void> truncate(int64_t size) override { throw file_not_writable(); }
		Future<Void> sync() override { throw file_not_writable(); }

		Future<int64_t> size() const override {
			TraceEvent(SevDebug, "BCGCSReadFileSize")
			    .detail("BucketName", bucketName)
			    .detail("ObjectName", objectName);

			return asyncTaskThread->execAsync(
			    [client = this->client, bucketName = this->bucketName, objectName = this->objectName] {
				    auto metadata = client->GetObjectMetadata(bucketName, objectName);
				    if (!metadata.ok()) {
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

		static constexpr size_t bufferLimit = 1 << 20; // 1MB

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
			TraceEvent(SevDebug, "BCGCSSync")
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
					// For resumable uploads, we'd need to track state across calls
					// For now, use simple InsertObject for each chunk
					auto writer = client->WriteObject(bucketName, objectName, gcs::NewResumableUploadSession());
					writer.write(buffer.data(), buffer.size());
					writer.Close();
					if (!writer.metadata().ok()) {
						printGCSError("WriteObject", writer.metadata().status());
						throw backup_error();
					}
					return Void();
				});
			}
			return Void();
		}

		Future<int64_t> size() const override {
			TraceEvent(SevDebug, "BCGCSSize").detail("BucketName", bucketName).detail("ObjectName", objectName);

			return asyncTaskThread->execAsync(
			    [client = this->client, bucketName = this->bucketName, objectName = this->objectName] {
				    auto metadata = client->GetObjectMetadata(bucketName, objectName);
				    if (!metadata.ok()) {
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

	static bool isDirectory(const std::string& objectName) { return objectName.size() && objectName.back() == '/'; }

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

		Reference<IAsyncFile> f =
		    makeReference<ReadFile>(self->asyncTaskThread, self->bucketName, fileName, self->client);

		if (self->usesEncryption() && !StringRef(fileName).startsWith("properties/"_sr)) {
			f = encryptFile(f, AsyncFileEncrypted::Mode::READ_ONLY);
		}
		return f;
	}

	ACTOR static Future<Reference<IBackupFile>> writeFile(BackupContainerGoogleCloudStorage* self,
	                                                      std::string fileName) {
		TraceEvent(SevDebug, "BCGCSCreateWriteFile")
		    .detail("BucketName", self->bucketName)
		    .detail("FileName", fileName);

		// Initialize empty object
		wait(self->asyncTaskThread.execAsync(
		    [client = self->client, bucketName = self->bucketName, fileName = fileName] {
			    auto metadata = client->InsertObject(bucketName, fileName, "");
			    if (!metadata.ok()) {
				    printGCSError("InsertObject", metadata.status());
				    throw backup_error();
			    }
			    return Void();
		    }));

		Reference<IAsyncFile> f =
		    makeReference<WriteFile>(self->asyncTaskThread, self->bucketName, fileName, self->client);

		if (self->usesEncryption() && !StringRef(fileName).startsWith("properties/"_sr)) {
			f = encryptFile(f, AsyncFileEncrypted::Mode::APPEND_ONLY);
		}
		return makeReference<BackupFile>(fileName, f);
	}

	static void listFiles(std::shared_ptr<GCSClient> const& client,
	                      const std::string& bucketName,
	                      const std::string& prefix,
	                      std::function<bool(std::string const&)> folderPathFilter,
	                      BackupContainerFileSystem::FilesAndSizesT& result) {
		for (auto&& object_metadata : client->ListObjects(bucketName, gcs::Prefix(prefix))) {
			if (!object_metadata.ok()) {
				printGCSError("ListObjects", object_metadata.status());
				throw backup_error();
			}
			if (isDirectory(object_metadata->name()) && (!folderPathFilter || folderPathFilter(object_metadata->name()))) {
				listFiles(client, bucketName, object_metadata->name(), folderPathFilter, result);
			} else {
				result.emplace_back(object_metadata->name(), object_metadata->size());
			}
		}
	}

	ACTOR static Future<Void> deleteContainer(BackupContainerGoogleCloudStorage* self, int* pNumDeleted) {
		state int filesToDelete = 0;
		if (pNumDeleted) {
			BackupContainerFileSystem::FilesAndSizesT files = wait(self->listFiles());
			filesToDelete = files.size();
		}

		TraceEvent(SevDebug, "BCGCSDeleteBucket")
		    .detail("FilesToDelete", filesToDelete)
		    .detail("BucketName", self->bucketName)
		    .detail("TrackNumDeleted", pNumDeleted != nullptr);

		// Delete all objects first
		wait(self->asyncTaskThread.execAsync([bucketName = self->bucketName, client = self->client] {
			for (auto&& object_metadata : client->ListObjects(bucketName)) {
				if (!object_metadata.ok()) {
					printGCSError("ListObjects", object_metadata.status());
					throw backup_error();
				}
				auto status = client->DeleteObject(bucketName, object_metadata->name());
				if (!status.ok()) {
					printGCSError("DeleteObject", status);
					throw backup_error();
				}
			}
			return Void();
		}));

		// Then delete the bucket
		wait(self->asyncTaskThread.execAsync([bucketName = self->bucketName, client = self->client] {
			auto status = client->DeleteBucket(bucketName);
			if (!status.ok()) {
				printGCSError("DeleteBucket", status);
				throw backup_error();
			}
			return Void();
		}));

		if (pNumDeleted) {
			*pNumDeleted += filesToDelete;
		}
		return Void();
	}
};

Future<bool> BackupContainerGoogleCloudStorage::objectExists(const std::string& objectName) {
	TraceEvent(SevDebug, "BCGCSCheckExists").detail("ObjectName", objectName).detail("BucketName", bucketName);

	return asyncTaskThread.execAsync(
	    [client = this->client, bucketName = this->bucketName, objectName = objectName] {
		    auto metadata = client->GetObjectMetadata(bucketName, objectName);
		    if (metadata.ok()) {
			    return true;
		    } else if (metadata.status().code() == google::cloud::StatusCode::kNotFound) {
			    return false;
		    } else {
			    printGCSError("GetObjectMetadata", metadata.status());
			    throw backup_error();
		    }
	    });
}

BackupContainerGoogleCloudStorage::BackupContainerGoogleCloudStorage(
    const std::string& projectId,
    const std::string& bucketName,
    const Optional<std::string>& encryptionKeyFileName)
  : bucketName(bucketName) {
	setEncryptionKey(encryptionKeyFileName);

	// Initialize GCS client with default credentials
	// This will use GOOGLE_APPLICATION_CREDENTIALS environment variable
	auto credentials = google::cloud::MakeGoogleDefaultCredentials();
	if (!credentials) {
		TraceEvent(SevError, "GCSCredentialsError").detail("Message", "Failed to create default credentials");
		throw backup_error();
	}

	client = std::make_shared<gcs::Client>(gcs::ClientOptions(*credentials).set_project_id(projectId));

	TraceEvent("GCSBackupInitialization")
	    .detail("ProjectId", projectId)
	    .detail("BucketName", bucketName)
	    .detail("Status", "Initialized");
}

void BackupContainerGoogleCloudStorage::addref() {
	return ReferenceCounted<BackupContainerGoogleCloudStorage>::addref();
}

void BackupContainerGoogleCloudStorage::delref() {
	return ReferenceCounted<BackupContainerGoogleCloudStorage>::delref();
}

Future<Void> BackupContainerGoogleCloudStorage::create() {
	TraceEvent(SevDebug, "BCGCSCreateBucket").detail("BucketName", bucketName);

	Future<Void> createBucketFuture = asyncTaskThread.execAsync([bucketName = this->bucketName, client = this->client] {
		auto metadata = client->GetBucketMetadata(bucketName);
		if (!metadata.ok()) {
			auto bucket_metadata = client->CreateBucket(bucketName, gcs::BucketMetadata());
			if (!bucket_metadata.ok()) {
				printGCSError("CreateBucket", bucket_metadata.status());
				throw backup_error();
			}
		}
		return Void();
	});

	Future<Void> encryptionSetupFuture = usesEncryption() ? encryptionSetupComplete() : Void();
	return createBucketFuture && encryptionSetupFuture;
}

Future<bool> BackupContainerGoogleCloudStorage::exists() {
	TraceEvent(SevDebug, "BCGCSCheckBucketExists").detail("BucketName", bucketName);

	return asyncTaskThread.execAsync([bucketName = this->bucketName, client = this->client] {
		auto metadata = client->GetBucketMetadata(bucketName);
		if (metadata.ok()) {
			return true;
		} else if (metadata.status().code() == google::cloud::StatusCode::kNotFound) {
			return false;
		} else {
			printGCSError("GetBucketMetadata", metadata.status());
			throw backup_error();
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
	TraceEvent(SevDebug, "BCGCSListFiles").detail("BucketName", bucketName).detail("Path", path);

	return asyncTaskThread.execAsync(
	    [client = this->client, bucketName = this->bucketName, path = path, folderPathFilter = folderPathFilter] {
		    FilesAndSizesT result;
		    BackupContainerGoogleCloudStorageImpl::listFiles(client, bucketName, path, folderPathFilter, result);
		    return result;
	    });
}

Future<Void> BackupContainerGoogleCloudStorage::deleteFile(const std::string& fileName) {
	TraceEvent(SevDebug, "BCGCSDeleteFile").detail("BucketName", bucketName).detail("FileName", fileName);

	return asyncTaskThread.execAsync([bucketName = this->bucketName, fileName = fileName, client = client]() {
		auto status = client->DeleteObject(bucketName, fileName);
		if (!status.ok() && status.code() != google::cloud::StatusCode::kNotFound) {
			printGCSError("DeleteObject", status);
			throw backup_error();
		}
		return Void();
	});
}

Future<Void> BackupContainerGoogleCloudStorage::deleteContainer(int* pNumDeleted) {
	return BackupContainerGoogleCloudStorageImpl::deleteContainer(this, pNumDeleted);
}

Future<std::vector<std::string>> BackupContainerGoogleCloudStorage::listURLs(const std::string& baseURL) {
	// TODO: Implement bucket listing across projects
	return std::vector<std::string>{};
}

std::string BackupContainerGoogleCloudStorage::getURLFormat() {
	return "gcs://<project_id>/<bucket_name>/";
}
