/*
 * BackupContainerGoogleCloudStorage.h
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

#if (!defined FDBCLIENT_BACKUP_CONTAINER_GOOGLE_CLOUD_STORAGE_H) && (defined BUILD_GCS_BACKUP)
#define FDBCLIENT_BACKUP_CONTAINER_GOOGLE_CLOUD_STORAGE_H
#pragma once

#include "fdbclient/AsyncTaskThread.h"
#include "fdbclient/BackupContainerFileSystem.h"

// Forward declarations for GCS types to avoid including full GCS headers here
namespace google {
namespace cloud {
namespace storage {
class Client;
} // namespace storage
} // namespace cloud
} // namespace google

class BackupContainerGoogleCloudStorage final : public BackupContainerFileSystem,
                                                ReferenceCounted<BackupContainerGoogleCloudStorage> {
	std::shared_ptr<google::cloud::storage::Client> client;
	std::string bucketName;
	AsyncTaskThread asyncTaskThread;

	Future<bool> objectExists(const std::string& objectName);

	friend class BackupContainerGoogleCloudStorageImpl;

public:
	BackupContainerGoogleCloudStorage(const std::string& projectId,
	                                  const std::string& bucketName,
	                                  const Optional<std::string>& encryptionKeyFileName);

	void addref() override;
	void delref() override;

	Future<Void> create() override;

	Future<bool> exists() override;

	Future<Reference<IAsyncFile>> readFile(const std::string& fileName) override;

	Future<Reference<IBackupFile>> writeFile(const std::string& fileName) override;

	Future<Void> writeEntireFile(const std::string& fileName, const std::string& fileContents) override;

	Future<FilesAndSizesT> listFiles(const std::string& path = "",
	                                 std::function<bool(std::string const&)> folderPathFilter = nullptr) override;

	Future<Void> deleteFile(const std::string& fileName) override;

	Future<Void> deleteContainer(int* pNumDeleted) override;

	static Future<std::vector<std::string>> listURLs(const std::string& baseURL);

	static std::string getURLFormat();
};

#endif
