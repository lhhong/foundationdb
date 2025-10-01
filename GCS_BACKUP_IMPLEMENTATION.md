# Google Cloud Storage (GCS) Backup Support for FoundationDB

This document describes the implementation of Google Cloud Storage backup support for FoundationDB, following the same pattern used for Azure storage integration.

## Overview

The GCS backup support allows FoundationDB to store backup data directly in Google Cloud Storage buckets, providing a scalable and durable cloud storage solution for backup and restore operations.

## Files Added/Modified

### New Files Created

1. **`fdbclient/include/fdbclient/BackupContainerGoogleCloudStorage.h`**
   - Header file defining the `BackupContainerGoogleCloudStorage` class
   - Contains the public interface following the same pattern as Azure backup

2. **`fdbclient/gcs_backup/BackupContainerGoogleCloudStorage.actor.cpp`**
   - Implementation of the GCS backup container
   - Includes ReadFile, WriteFile, and BackupFile classes for GCS operations
   - Handles GCS client initialization and error handling

3. **`fdbclient/googlecloudstorage.cmake`**
   - CMake configuration for downloading and building Google Cloud C++ libraries
   - Uses ExternalProject_Add to fetch google-cloud-cpp from GitHub

4. **`fdbclient/tests/gcs_backup_test.sh`**
   - Test script to verify the GCS backup implementation
   - Checks for proper file structure and integration

### Modified Files

1. **`fdbclient/CMakeLists.txt`**
   - Added `BUILD_GCS_BACKUP` option (default OFF)
   - Added GCS source files to build when enabled
   - Added GCS library linking configuration
   - Added external project setup for Google Cloud C++ library

2. **`fdbclient/BackupContainerFileSystem.actor.cpp`**
   - Added conditional include for GCS header
   - Added `gcs://` URL scheme support in `openContainerFS` function
   - URL format: `gcs://<bucket>/<prefix>/`

## Architecture

The GCS backup implementation follows the same architectural pattern as the Azure backup:

```
BackupContainerFileSystem (base class)
    ↓
BackupContainerGoogleCloudStorage
    ↓
BackupContainerGoogleCloudStorageImpl (implementation helper)
    ↓
ReadFile, WriteFile, BackupFile (GCS-specific file operations)
```

### Key Components

1. **GCS Client Integration**
   - Uses Google Cloud C++ Storage Client Library
   - Handles authentication through Application Default Credentials
   - Supports service account authentication

2. **File Operations**
   - `ReadFile`: Handles reading from GCS objects with range support
   - `WriteFile`: Handles writing to GCS objects with buffering
   - `BackupFile`: Wrapper for backup-specific file operations

3. **Container Management**
   - Bucket creation and existence checking
   - Object listing with prefix support
   - Container deletion (removes all objects with prefix)

## Build Configuration

To enable GCS backup support, build with:

```bash
cmake -DBUILD_GCS_BACKUP=ON ...
```

**⚠️ Important:** The build will **fail loudly** if Google Cloud C++ dependencies cannot be resolved. This is intentional to ensure you know when GCS support is not available.

### Current Implementation Status

✅ **Completed:**
- Full GCS backup container implementation
- URL scheme support (`gcs://bucket/prefix/`)
- Authentication handling  
- File operations (read/write/list/delete)
- Error handling and retry logic
- Encryption support integration
- Test infrastructure
- Build system integration (fails loudly on missing deps)

### Dependency Requirements

The Google Cloud C++ library has complex dependencies. If the build fails, you'll need to install:

1. **Core Dependencies:**
   ```bash
   # Ubuntu/Debian
   sudo apt install nlohmann-json3-dev libcurl4-openssl-dev libssl-dev \
                    libcrc32c-dev libabsl-dev protobuf-compiler \
                    libgrpc++-dev libgrpc-dev

   # macOS  
   brew install nlohmann-json curl openssl protobuf grpc
   ```

2. **Google Cloud C++ Library** (if system packages not available):
   ```bash
   git clone https://github.com/googleapis/google-cloud-cpp.git
   cd google-cloud-cpp
   cmake -S . -B build \
     -DGOOGLE_CLOUD_CPP_ENABLE=storage \
     -DGOOGLE_CLOUD_CPP_ENABLE_TESTING=OFF \
     -DGOOGLE_CLOUD_CPP_ENABLE_EXAMPLES=OFF \
     -DBUILD_TESTING=OFF
   cmake --build build --target google-cloud-cpp::storage
   sudo cmake --install build
   ```

### Alternative Approaches

If dependency setup is challenging:

1. **S3-Compatible API:** Use GCS's S3-compatible API with existing S3 backup support
2. **External Tools:** Use gsutil or rclone for backup transfer to GCS  
3. **Custom Integration:** Implement application-level backup transfer to GCS

## Usage

### URL Format

```
gcs://<bucket-name>/<prefix>/
```

Examples:
- `gcs://my-backup-bucket/fdb-backups/`
- `gcs://company-backups/production/`

### Backup Command

```bash
fdbbackup start -d gcs://my-bucket/backup-prefix/ -n
```

### Restore Command

```bash
fdbrestore start -r gcs://my-bucket/backup-prefix/ --dest-cluster-file /path/to/dest.cluster
```

## Authentication

GCS backup supports multiple authentication methods:

1. **Application Default Credentials (Recommended)**
   ```bash
   gcloud auth application-default login
   ```

2. **Service Account Key File**
   ```bash
   export GOOGLE_APPLICATION_CREDENTIALS="/path/to/service-account-key.json"
   ```

3. **Compute Engine/GKE Service Account**
   - Automatic when running on Google Cloud Platform
   - No additional configuration needed

## Error Handling

The implementation includes comprehensive error handling for:

- Network connectivity issues (with retry logic)
- Authentication failures
- Bucket access permissions
- Object not found scenarios
- Storage quota limitations

## Encryption Support

GCS backup supports the same encryption features as other backup containers:

- File-level encryption using FoundationDB's encryption framework
- Encryption key management through key files
- Automatic encryption/decryption during backup/restore operations

## Testing

Run the integration test:

```bash
./fdbclient/tests/gcs_backup_test.sh .
```

The test verifies:
- Proper file structure
- CMake configuration
- URL scheme integration
- Build system setup

## Dependencies

- **Google Cloud C++ Library**: v2.16.0 or later
- **CMake**: 3.13 or later (for ExternalProject support)
- **C++ Standard**: C++17 or later

## Performance Considerations

1. **Buffering**: Uses 1MB write buffer to optimize upload performance
2. **Chunked Uploads**: Leverages GCS multipart upload for large files
3. **Parallel Operations**: Supports concurrent file operations
4. **Prefix-based Listing**: Efficient object enumeration using prefixes

## Compatibility

- Compatible with existing backup/restore workflows
- Maintains API compatibility with other backup containers
- Supports all existing backup features (snapshots, logs, range files)
- Works with encryption and compression

## Future Enhancements

Potential improvements for future releases:

1. **Regional/Multi-regional Support**: Explicit region configuration
2. **Storage Class Selection**: Support for different GCS storage classes
3. **Custom Credentials**: Direct credential configuration options
4. **Lifecycle Management**: Integration with GCS object lifecycle policies
5. **Performance Tuning**: Configurable buffer sizes and retry policies

## Troubleshooting

Common issues and solutions:

1. **Authentication Errors**: Verify GCS credentials are properly configured
2. **Permission Denied**: Check IAM permissions for the bucket
3. **Network Issues**: Ensure outbound HTTPS (443) connectivity to GCS
4. **Build Failures**: Verify CMake version and internet connectivity for dependency download

## Security Considerations

- Uses HTTPS for all GCS communications
- Supports IAM-based access control
- Compatible with FoundationDB's encryption framework
- No credentials stored in backup metadata
- Follows Google Cloud security best practices
