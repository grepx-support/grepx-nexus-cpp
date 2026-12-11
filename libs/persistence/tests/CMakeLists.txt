# Copyright (c) 2026 GrepX Private Limited (grepx.sg). All rights reserved.
# This file is part of the GrepX platform and is proprietary and confidential.
# Unauthorised copying, use, modification or distribution is strictly prohibited.

nexus_add_test(nexus_persistence_sqlite_test SOURCE sqlite_snapshot_store_test.cpp LINK_LIBRARIES nexus_persistence)
nexus_add_test(nexus_persistence_pinned_select_test SOURCE pinned_select_test.cpp LINK_LIBRARIES nexus_persistence)
