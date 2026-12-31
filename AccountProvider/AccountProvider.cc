// This module is the one unit of its binary that holds libs/monocypher.h.
#define ETCS_MONOCYPHER_IMPLEMENTATION
#include "AccountProvider.h"

ETCS_MODULE_EXPORT_MAIN(AccountProvider, "Accounts Desk Account Login SessionKey Letter Member Signer")

ETCS_TAG_BLOCK_HYBRID(Accounts,
    (Use, Open, Close, IsOpen, Invite, Epoch, EndEpoch, Whose, Grant, Owns, Recover, Settle, Cancel, Count,
     NextLetter, Delete),
    (Letters))
ETCS_TAG_BLOCK_BASIC(Desk,
    SignUp, SignIn, SignOut, EndKey, Renew, Forgot, NewPassword, ChangePassword, NewAddress, ConfirmAddress,
    Enter, Owned, Open, Close, Delete)
ETCS_TAG_BLOCK_BASIC(Account, Open, Close, IsOpen)
ETCS_TAG_BLOCK_BASIC(Login, Open, Close, IsOpen)
ETCS_TAG_BLOCK_BASIC(SessionKey, Close, IsOpen)
ETCS_TAG_BLOCK_BASIC(Letter, To, Subject, Body, Sent)
ETCS_TAG_BLOCK_BASIC(Member,
    At, Loader, SignUp, SignIn, SignOut, EndOthers, Renew, Forgot, NewPassword, ChangePassword,
    NewAddress, ConfirmAddress, Who, IsOpen, Token, Owned, Resume, Announce, Delete)
ETCS_TAG_BLOCK_BASIC(Signer, Public)
