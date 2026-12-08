(* Dedicated test runner executable: registers Test.test and test RPCs
   without linking them into the production unison binary. *)
let () = ignore Test.test

module TopLevel = Main.Body(Uitext.Body)
