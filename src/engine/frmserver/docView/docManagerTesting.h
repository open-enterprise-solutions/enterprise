#ifndef __DOC_MANAGER_TESTING_H__
#define __DOC_MANAGER_TESTING_H__

#include "frmserver/docView/docView.h"

// THE TESTING APPLICATION'S DOC MANAGER — the base set, the list of the scenarios attached to the base, and one opened from a file.
class FRMSERVER_API ibDocManagerTesting : public ibDocManager {
public:
	ibDocManagerTesting();

protected:
	ibDocManagerTesting(const ibDocManagerTesting&) = delete;
	ibDocManagerTesting& operator=(const ibDocManagerTesting&) = delete;
};

#endif
