# Patches Boost.Test headers for ftlc-0.4.28 to compile them. Usage: sed -E -f <this file> <header>.

# boost/test/utils/named_params.hpp: chaining 3 or more named parameters with operator, fails with "call to 'operator,' is ambiguous".
# Replace the using-declaration of operator, with an equivalent member function.
s/^( *)using +nfp_detail::named_parameter_base<named_parameter_combine<NP,Rest> >::operator,;/\1template<typename NP2> named_parameter_combine<NP2,self_type> operator,( NP2 const\& np ) const { return named_parameter_combine<NP2,self_type>( np, *this ); }/

# boost/test/utils/class_properties.hpp: conversion operators inherited from template base classes are ignored for function arguments.
# Redeclare the conversion operator in the derived classes.
s/^( *)(readonly_property|readwrite_property)\(\)( : base_prop\(\))? \{\}/&\n\1operator typename base_prop::read_access_t() const { return base_prop::value; }/
s/^( *BOOST_JOIN\( readonly_property, __LINE__ \)\(\) \{\}) +\\$/\1 operator base_prop::read_access_t() const { return base_prop::value; } \\/
