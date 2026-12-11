#include "ServiceIdentityProbe.hpp"

namespace nexus::test
{
    ServiceId ServiceIdentityFromSharedLibrary()
    {
        return ServiceId{ "nexus.test.echo" };
    }
}
